import { createRemoteJWKSet, jwtVerify, type JWTVerifyGetKey } from 'jose';
import { HttpError } from './http';

export interface HumanEnv {
  DB: D1Database;
  ACCESS_ISSUER: string;
  ACCESS_AUD: string;
  DASHBOARD_HOSTNAME: string;
  SITE_ID: string;
}
export interface Human {
  siteId: string;
  email: string;
  role: 'viewer' | 'admin';
}
const keySets = new Map<string, ReturnType<typeof createRemoteJWKSet>>();

/** Exported separately for cryptographic unit testing; production always uses
 * the issuer from trusted deployment configuration, never token jku/x5u. */
export async function verifyAccessToken(
  token: string,
  issuer: string,
  audience: string,
  key: JWTVerifyGetKey,
): Promise<string> {
  try {
    const { payload } = await jwtVerify(token, key, {
      issuer,
      audience,
      algorithms: ['RS256'],
      requiredClaims: ['exp', 'iat', 'sub', 'email'],
    });
    if (
      typeof payload.email !== 'string' ||
      payload.email.length > 254 ||
      !payload.email.includes('@')
    )
      throw new Error('invalid email');
    return payload.email.toLowerCase();
  } catch {
    throw new HttpError(401, 'access_token_invalid');
  }
}

export async function authenticateHuman(
  request: Request,
  env: HumanEnv,
): Promise<Human> {
  if (
    !env.ACCESS_ISSUER ||
    !env.ACCESS_AUD ||
    !env.DASHBOARD_HOSTNAME ||
    !env.SITE_ID
  )
    throw new HttpError(503, 'access_not_configured');
  if (!/^https:\/\/[a-z0-9-]+\.cloudflareaccess\.com$/.test(env.ACCESS_ISSUER))
    throw new HttpError(503, 'access_not_configured');
  if (new URL(request.url).hostname !== env.DASHBOARD_HOSTNAME.toLowerCase())
    throw new HttpError(403, 'hostname_not_allowed');
  const token = request.headers.get('Cf-Access-Jwt-Assertion');
  if (!token || token.length > 8192)
    throw new HttpError(401, 'access_token_required');
  let key = keySets.get(env.ACCESS_ISSUER);
  if (!key) {
    key = createRemoteJWKSet(
      new URL(`${env.ACCESS_ISSUER}/cdn-cgi/access/certs`),
      { timeoutDuration: 5000, cooldownDuration: 30_000, cacheMaxAge: 600_000 },
    );
    if (keySets.size >= 4) keySets.clear();
    keySets.set(env.ACCESS_ISSUER, key);
  }
  const email = await verifyAccessToken(
    token,
    env.ACCESS_ISSUER,
    env.ACCESS_AUD,
    key,
  );
  const role = await env.DB.prepare(
    'SELECT role FROM user_roles WHERE site_id=? AND email=?',
  )
    .bind(env.SITE_ID, email)
    .first<{ role: 'viewer' | 'admin' }>();
  if (!role || (role.role !== 'admin' && role.role !== 'viewer'))
    throw new HttpError(403, 'not_invited');
  return { siteId: env.SITE_ID, email, role: role.role };
}

export function requireAdministrator(request: Request, human: Human): void {
  if (human.role !== 'admin')
    throw new HttpError(403, 'administrator_required');
  const url = new URL(request.url);
  if (
    request.headers.get('origin') !== url.origin ||
    request.headers.get('x-cabin-request') !== '1'
  )
    throw new HttpError(403, 'csrf_failed');
}
