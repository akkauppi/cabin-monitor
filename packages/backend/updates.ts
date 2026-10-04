import catalog from './firmware-releases.json';
import type { FirmwareRelease, GatewayHealth } from '../contracts/operations';
import { authenticateGateway } from './gateway-auth';
import { HttpError } from './http';

export const releases = catalog as FirmwareRelease[];
export type Update = {
  gateway_id: string;
  request_id: string;
  sha256: string;
  version: string;
  elf_sha256: string;
  created_at: number;
  expires_at: number;
  updated_at: number;
  status: string;
  detail: string;
};
const active = ['queued', 'downloading', 'booting'];
export async function requestUpdate(
  db: D1Database,
  site: string,
  gateway: string,
  body: unknown,
  now = Math.floor(Date.now() / 1000),
) {
  const input = body as { sha256?: unknown; confirm?: unknown };
  if (
    !input ||
    typeof input !== 'object' ||
    Array.isArray(input) ||
    Object.keys(input).sort().join() !== 'confirm,sha256' ||
    input.confirm !== true
  )
    throw new HttpError(400, 'update_confirmation_required');
  const release = releases.find((r) => r.sha256 === input.sha256);
  if (!release) throw new HttpError(400, 'release_not_available');
  const bridge = await db
    .prepare(
      'SELECT health_json,health_at FROM gateways WHERE id=? AND site_id=? AND revoked_at IS NULL',
    )
    .bind(gateway, site)
    .first<{ health_json: string | null; health_at: number | null }>();
  if (!bridge) throw new HttpError(404, 'gateway_not_found');
  if (!bridge.health_json || !bridge.health_at || now - bridge.health_at > 180)
    throw new HttpError(409, 'gateway_not_ready');
  const health = JSON.parse(bridge.health_json) as GatewayHealth;
  if (
    !health.storage_ready ||
    health.ota_status === 'booting' ||
    health.ota_status === 'downloading'
  )
    throw new HttpError(409, 'gateway_not_ready');
  if (health.elf_sha256 === release.elf_sha256)
    throw new HttpError(409, 'already_installed');
  const requestId = crypto.randomUUID().replaceAll('-', '');
  const row = await db
    .prepare(
      `INSERT INTO gateway_updates(gateway_id,request_id,sha256,version,elf_sha256,created_at,expires_at,updated_at,status)
    VALUES(?,?,?,?,?,?,?,?,'queued') ON CONFLICT(gateway_id) DO UPDATE SET
    request_id=excluded.request_id,sha256=excluded.sha256,version=excluded.version,elf_sha256=excluded.elf_sha256,
    created_at=excluded.created_at,expires_at=excluded.expires_at,updated_at=excluded.updated_at,status='queued',detail=''
    WHERE gateway_updates.status NOT IN ('queued','downloading','booting') OR gateway_updates.expires_at<=?
    RETURNING *`,
    )
    .bind(
      gateway,
      requestId,
      release.sha256,
      release.version,
      release.elf_sha256,
      now,
      now + 86400,
      now,
      now,
    )
    .first();
  if (!row) throw new HttpError(409, 'update_in_progress');
  return row;
}
export async function cancelUpdate(
  db: D1Database,
  site: string,
  gateway: string,
  now = Math.floor(Date.now() / 1000),
) {
  const row = await db
    .prepare(
      `UPDATE gateway_updates SET status='cancelled',updated_at=?
    WHERE gateway_id=? AND status='queued' AND EXISTS(SELECT 1 FROM gateways WHERE id=? AND site_id=?) RETURNING *`,
    )
    .bind(now, gateway, gateway, site)
    .first();
  if (!row) throw new HttpError(409, 'update_cannot_cancel');
  return row;
}
export async function updateForHealth(
  db: D1Database,
  health: GatewayHealth,
  now: number,
) {
  let update = await db
    .prepare('SELECT * FROM gateway_updates WHERE gateway_id=?')
    .bind(health.gateway_id)
    .first<Update>();
  if (!update || !active.includes(update.status)) return null;
  let status = update.status,
    detail = '';
  if (health.ota_request_id === update.request_id) {
    if (
      health.ota_status === 'confirmed' &&
      health.elf_sha256 === update.elf_sha256
    )
      status = 'confirmed';
    else if (health.ota_status === 'failed') {
      status = 'failed';
      detail = health.ota_detail;
    } else if (health.ota_status === 'downloading' && status === 'queued')
      status = 'downloading';
    else if (health.ota_status === 'booting') status = 'booting';
  }
  if (active.includes(status) && update.expires_at <= now) status = 'expired';
  if (status !== update.status) {
    await db
      .prepare(
        'UPDATE gateway_updates SET status=?,detail=?,updated_at=? WHERE gateway_id=? AND request_id=? AND status=?',
      )
      .bind(
        status,
        detail,
        now,
        health.gateway_id,
        update.request_id,
        update.status,
      )
      .run();
    update = { ...update, status };
  }
  if (update.status === 'queued') {
    // Claim before returning the command. Cancellation is only promised while
    // queued; it cannot revoke a binary download already in progress.
    const claimed = await db
      .prepare(
        "UPDATE gateway_updates SET status='downloading',updated_at=? WHERE gateway_id=? AND request_id=? AND status='queued' RETURNING request_id",
      )
      .bind(now, health.gateway_id, update.request_id)
      .first();
    if (!claimed) return null;
    update = { ...update, status: 'downloading' };
  }
  if (
    update.status !== 'downloading' ||
    health.ota_request_id === update.request_id
  )
    return null;
  const release = releases.find((r) => r.sha256 === update!.sha256);
  return release ? { ...release, request_id: update.request_id } : null;
}
export async function firmwareAsset(
  request: Request,
  db: D1Database,
  assets: Fetcher | undefined,
  hash: string,
  now = Math.floor(Date.now() / 1000),
) {
  const gateway = await authenticateGateway(request, db);
  const release = releases.find((r) => r.sha256 === hash);
  const update = await db
    .prepare(
      `SELECT request_id FROM gateway_updates WHERE gateway_id=? AND sha256=?
    AND status IN ('queued','downloading') AND expires_at>?`,
    )
    .bind(gateway.id, hash, now)
    .first();
  if (!assets || !release || !update)
    throw new HttpError(404, 'firmware_not_available');
  const url = new URL(request.url);
  url.pathname = `/firmware/${hash}.bin`;
  url.search = '';
  const result = await assets.fetch(new Request(url, { method: 'GET' }));
  if (!result.ok) throw new HttpError(503, 'firmware_unavailable');
  return new Response(result.body, {
    headers: {
      'Content-Type': 'application/octet-stream',
      'Content-Length': String(release.size),
      'Cache-Control': 'private, no-store',
      'X-Content-Type-Options': 'nosniff',
    },
  });
}
