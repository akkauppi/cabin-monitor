import { ingest, type GatewayEnv } from '../../../packages/backend/ingest';
import { HttpError, json } from '../../../packages/backend/http';
import { enroll } from '../../../packages/backend/enrollment';
import { getGatewayConfiguration } from '../../../packages/backend/configuration';
import { pollDiscovery } from '../../../packages/backend/discovery';
import { scheduledCleanup } from '../../../packages/backend/retention';
import {
  heartbeat,
  scheduledOperations,
} from '../../../packages/backend/operations';
import { firmwareAsset } from '../../../packages/backend/updates';

interface Env extends GatewayEnv {
  ASSETS?: Fetcher;
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const url = new URL(request.url);
    if (
      url.protocol !== 'https:' &&
      url.hostname !== 'localhost' &&
      url.hostname !== '127.0.0.1'
    )
      return json({ error: 'https_required' }, 400);
    try {
      const firmware = url.pathname.match(/^\/v1\/firmware\/([a-f0-9]{64})$/);
      if (firmware) {
        if (request.method !== 'GET')
          throw new HttpError(405, 'method_not_allowed');
        return await firmwareAsset(request, env.DB, env.ASSETS, firmware[1]);
      }
      const method = url.pathname === '/v1/config' ? 'GET' : 'POST';
      if (
        ![
          '/v1/ingest',
          '/v1/enroll',
          '/v1/config',
          '/v1/discovery',
          '/v1/health',
        ].includes(url.pathname)
      )
        return json({ error: 'not_found' }, 404);
      if (request.method !== method)
        return json({ error: 'method_not_allowed' }, 405);
      if (url.pathname === '/v1/health')
        return await heartbeat(request, env.DB);
      if (url.pathname === '/v1/enroll') return await enroll(request, env.DB);
      if (url.pathname === '/v1/discovery')
        return await pollDiscovery(request, env.DB);
      if (url.pathname === '/v1/config')
        return await getGatewayConfiguration(request, env.DB);
      return await ingest(request, env);
    } catch (error) {
      if (error instanceof HttpError)
        return json({ error: error.code }, error.status);
      return json(
        {
          error: /quota|SQLITE_FULL|database or disk is full/i.test(
            String(error),
          )
            ? 'quota_exhausted'
            : 'storage_unavailable',
          retryable: true,
        },
        503,
      );
    }
  },
  async scheduled(_event: ScheduledController, env: GatewayEnv) {
    await env.DB.prepare('DELETE FROM gateway_discovery WHERE expires_at<=?')
      .bind(Math.floor(Date.now() / 1000))
      .run();
    await scheduledCleanup(env.DB);
    await scheduledOperations(env.DB);
  },
};
