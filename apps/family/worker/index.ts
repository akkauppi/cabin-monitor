import { getCurrent } from '../../../packages/backend/data';
import { getHistory } from '../../../packages/backend/history';
import { familyEnabled } from '../../../packages/backend/family';
import { HttpError } from '../../../packages/backend/http';
import { secure } from '../../dashboard/worker/security';

interface Env {
  DB: D1Database;
  ASSETS: Fetcher;
  SITE_ID: string;
  FAMILY_HOSTNAME: string;
}
export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    try {
      const url = new URL(request.url);
      if (!env.FAMILY_HOSTNAME || url.hostname !== env.FAMILY_HOSTNAME)
        throw new HttpError(403, 'invalid_host');
      if (!['GET', 'HEAD'].includes(request.method))
        throw new HttpError(405, 'read_only');
      if (!(await familyEnabled(env.DB, env.SITE_ID)))
        return secure(
          new Response(
            'Katselulinkki ei ole käytössä. Pyydä mökin omistajaa ottamaan se käyttöön.',
            {
              status: 403,
              headers: { 'Content-Type': 'text/plain; charset=utf-8' },
            },
          ),
        );
      if (url.pathname === '/api/me')
        return secure(Response.json({ role: 'viewer', shared: true }));
      if (url.pathname === '/api/current') {
        const data = await getCurrent(env.DB, env.SITE_ID);
        // Family viewing omits site identity, hardware IDs and gateway IDs.
        return secure(
          Response.json({
            ...data,
            site: { name: 'Mökin olosuhteet', timezone: data.site.timezone },
            gateways: [],
            sensors: data.sensors.map(
              ({ external_id: _external, ...sensor }) => ({
                ...sensor,
                external_id: String(sensor.id),
                latest: sensor.latest
                  ? {
                      ...sensor.latest,
                      sensor_id: undefined,
                      boot_id: undefined,
                      record_id: undefined,
                    }
                  : null,
              }),
            ),
          }),
        );
      }
      if (url.pathname === '/api/history')
        return secure(
          Response.json(await getHistory(env.DB, env.SITE_ID, url)),
        );
      if (url.pathname.startsWith('/api/') || url.pathname.startsWith('/v1/'))
        throw new HttpError(404, 'not_found');
      return secure(await env.ASSETS.fetch(request));
    } catch (error) {
      return secure(
        Response.json(
          {
            error:
              error instanceof HttpError ? error.code : 'service_unavailable',
          },
          { status: error instanceof HttpError ? error.status : 503 },
        ),
      );
    }
  },
};
