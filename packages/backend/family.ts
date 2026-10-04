import { HttpError } from './http';

export async function familyEnabled(
  db: D1Database,
  siteId: string,
): Promise<boolean> {
  const row = await db
    .prepare('SELECT enabled FROM family_view WHERE site_id=?')
    .bind(siteId)
    .first<{ enabled: number }>();
  return row?.enabled === 1;
}
export async function setFamilyEnabled(
  db: D1Database,
  siteId: string,
  body: unknown,
) {
  if (
    !body ||
    typeof body !== 'object' ||
    Array.isArray(body) ||
    Object.keys(body).join() !== 'enabled' ||
    typeof (body as { enabled?: unknown }).enabled !== 'boolean'
  )
    throw new HttpError(400, 'invalid_family_setting');
  const enabled = (body as { enabled: boolean }).enabled;
  await db
    .prepare(
      `INSERT INTO family_view(site_id,enabled,updated_at) VALUES(?,?,?)
    ON CONFLICT(site_id) DO UPDATE SET enabled=excluded.enabled,updated_at=excluded.updated_at`,
    )
    .bind(siteId, enabled ? 1 : 0, Math.floor(Date.now() / 1000))
    .run();
  return { enabled };
}
