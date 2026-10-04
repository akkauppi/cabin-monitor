import { enrollmentSchema } from '../contracts/index';
import { readGatewayConfiguration } from './configuration';
import { HttpError, json, readBoundedJson, sha256 } from './http';

export async function enroll(
  request: Request,
  db: D1Database,
  now = Math.floor(Date.now() / 1000),
): Promise<Response> {
  // Cloudflare overwrites this header at its edge. A missing address uses a
  // shared slot, including local development. Prefix collisions share a limit.
  const digest = await sha256(
    request.headers.get('CF-Connecting-IP') ?? 'unknown',
  );
  const minute = Math.floor(now / 60);
  const allowed = await db
    .prepare(
      `INSERT INTO enrollment_rate_limits(slot,minute,attempts) VALUES(?,?,1)
    ON CONFLICT(slot) DO UPDATE SET minute=excluded.minute,attempts=CASE WHEN enrollment_rate_limits.minute<>excluded.minute THEN 1 ELSE enrollment_rate_limits.attempts+1 END
    WHERE enrollment_rate_limits.minute<>excluded.minute OR enrollment_rate_limits.attempts<10 RETURNING attempts`,
    )
    .bind(parseInt(digest.slice(0, 2), 16), minute)
    .first();
  if (!allowed) {
    const response = json(
      { error: 'enrollment_rate_limited', retryable: true },
      429,
    );
    response.headers.set('Retry-After', String(60 - (now % 60)));
    return response;
  }
  const parsed = enrollmentSchema.safeParse(
    await readBoundedJson(request, 1024),
  );
  if (!parsed.success) throw new HttpError(400, 'invalid_enrollment');
  const body = parsed.data;
  const [tokenHash, deviceHash] = await Promise.all([
    sha256(body.enrollment_token),
    sha256(body.device_token),
  ]);
  // The trigger installs the credential in the same transaction as the claim.
  // Concurrent different devices cannot both move redeemed_at from NULL.
  await db
    .prepare(
      `UPDATE enrollments SET redeemed_at=?,redemption_id=?,device_token_hash=?
    WHERE token_hash=? AND redeemed_at IS NULL AND revoked_at IS NULL AND expires_at>?
    AND EXISTS(SELECT 1 FROM gateways WHERE id=enrollments.gateway_id AND revoked_at IS NULL)`,
    )
    .bind(now, body.redemption_id, deviceHash, tokenHash, now)
    .run();
  const claimed = await db
    .prepare(
      `SELECT e.gateway_id FROM enrollments e JOIN gateways g ON g.id=e.gateway_id
    WHERE e.token_hash=? AND e.redemption_id=? AND e.device_token_hash=? AND e.redeemed_at IS NOT NULL
      AND e.revoked_at IS NULL AND g.revoked_at IS NULL AND g.token_hash=?`,
    )
    .bind(tokenHash, body.redemption_id, deviceHash, deviceHash)
    .first<{ gateway_id: string }>();
  // Uniform refusal hides existence/expiry/revocation. Identical already-bound
  // proof works after expiry, until revoked or rotated; it cannot claim again.
  if (!claimed) throw new HttpError(401, 'enrollment_unavailable');
  await db
    .prepare(
      'UPDATE gateways SET last_contact_at=? WHERE id=? AND revoked_at IS NULL AND (last_contact_at IS NULL OR last_contact_at<?)',
    )
    .bind(now, claimed.gateway_id, now)
    .run();
  return json({
    schema_version: 1,
    gateway_id: claimed.gateway_id,
    configuration: await readGatewayConfiguration(db, claimed.gateway_id),
  });
}
