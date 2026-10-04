import { HttpError, sha256 } from './http';

export async function authenticateGateway(request: Request, db: D1Database) {
  const token = request.headers
    .get('authorization')
    ?.match(/^Bearer ([A-Za-z0-9_-]{43,128})$/)?.[1];
  if (!token) throw new HttpError(401, 'invalid_gateway_token');
  const gateway = await db
    .prepare(
      'SELECT g.id,g.site_id,g.config_version,s.timezone FROM gateways g JOIN sites s ON s.id=g.site_id WHERE g.token_hash=? AND g.revoked_at IS NULL',
    )
    .bind(await sha256(token))
    .first<{
      id: string;
      site_id: string;
      config_version: number;
      timezone: string;
    }>();
  if (!gateway) throw new HttpError(401, 'invalid_gateway_token');
  return gateway;
}
