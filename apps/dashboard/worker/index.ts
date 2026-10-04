import { secure } from './security';
import {
  operationsStatus,
  saveAlertSettings,
} from '../../../packages/backend/operations';
import { requestUpdate, cancelUpdate } from '../../../packages/backend/updates';
import { getHistory } from '../../../packages/backend/history';
import {
  cleanupDays,
  cleanupStorage,
  storageStatus,
} from '../../../packages/backend/retention';
import {
  familyEnabled,
  setFamilyEnabled,
} from '../../../packages/backend/family';
import {
  authenticateHuman,
  requireAdministrator,
  type HumanEnv,
} from '../../../packages/backend/auth';
import { getCurrent } from '../../../packages/backend/data';
import { HttpError, readBoundedJson } from '../../../packages/backend/http';
import {
  readGatewayConfiguration,
  updateGatewayConfiguration,
} from '../../../packages/backend/configuration';
import {
  getDiscovery,
  startDiscovery,
  cancelDiscovery,
} from '../../../packages/backend/discovery';

interface Env extends HumanEnv {
  ASSETS: Fetcher;
  FAMILY_ORIGIN?: string;
}
export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    try {
      const human = await authenticateHuman(request, env);
      const url = new URL(request.url);
      if (url.pathname === '/api/operations') {
        if (human.role !== 'admin')
          throw new HttpError(403, 'administrator_required');
        if (request.method === 'PATCH') {
          requireAdministrator(request, human);
          await saveAlertSettings(
            env.DB,
            human.siteId,
            await readBoundedJson(request, 256),
          );
        } else if (request.method !== 'GET')
          throw new HttpError(405, 'method_not_allowed');
        return secure(
          Response.json(await operationsStatus(env.DB, human.siteId)),
        );
      }
      const updateRoute = url.pathname.match(
        /^\/api\/gateways\/([A-Za-z0-9_-]{1,64})\/update$/,
      );
      if (updateRoute) {
        requireAdministrator(request, human);
        if (request.method === 'POST')
          return secure(
            Response.json(
              await requestUpdate(
                env.DB,
                human.siteId,
                updateRoute[1],
                await readBoundedJson(request, 256),
              ),
            ),
          );
        if (request.method === 'DELETE')
          return secure(
            Response.json(
              await cancelUpdate(env.DB, human.siteId, updateRoute[1]),
            ),
          );
        throw new HttpError(405, 'method_not_allowed');
      }
      if (
        url.pathname === '/api/storage' ||
        url.pathname === '/api/storage/cleanup'
      ) {
        if (human.role !== 'admin')
          throw new HttpError(403, 'administrator_required');
        if (url.pathname === '/api/storage' && request.method === 'GET') {
          const values = url.searchParams.getAll('days');
          if (
            values.length > 1 ||
            (values.length === 1 && !/^(1|7|30)$/.test(values[0]))
          )
            throw new HttpError(400, 'invalid_cleanup_days');
          return secure(
            Response.json(
              await storageStatus(
                env.DB,
                human.siteId,
                values.length ? cleanupDays(Number(values[0])) : undefined,
              ),
            ),
          );
        }
        if (
          url.pathname === '/api/storage/cleanup' &&
          request.method === 'POST'
        ) {
          requireAdministrator(request, human);
          const body = (await readBoundedJson(request, 256)) as {
            detail_days?: unknown;
            confirm?: unknown;
          } | null;
          if (
            !body ||
            typeof body !== 'object' ||
            Array.isArray(body) ||
            Object.keys(body).sort().join() !== 'confirm,detail_days' ||
            body.confirm !== true
          )
            throw new HttpError(400, 'cleanup_confirmation_required');
          const days = cleanupDays(body.detail_days);
          const removed = await cleanupStorage(env.DB, human.siteId, days);
          return secure(
            Response.json({
              removed,
              status: await storageStatus(env.DB, human.siteId, days),
            }),
          );
        }
        throw new HttpError(405, 'method_not_allowed');
      }
      if (url.pathname === '/api/family') {
        if (human.role !== 'admin')
          throw new HttpError(403, 'administrator_required');
        if (request.method === 'PATCH') {
          requireAdministrator(request, human);
          await setFamilyEnabled(
            env.DB,
            human.siteId,
            await readBoundedJson(request, 256),
          );
        } else if (request.method !== 'GET')
          throw new HttpError(405, 'method_not_allowed');
        return secure(
          Response.json({
            enabled: await familyEnabled(env.DB, human.siteId),
            url: env.FAMILY_ORIGIN ?? null,
          }),
        );
      }
      const discoveryRoute = url.pathname.match(
        /^\/api\/gateways\/([A-Za-z0-9_-]{1,64})\/discovery$/,
      );
      if (discoveryRoute) {
        if (human.role !== 'admin')
          throw new HttpError(403, 'administrator_required');
        const gatewayId = discoveryRoute[1];
        if (request.method === 'GET')
          return secure(
            Response.json(await getDiscovery(env.DB, human.siteId, gatewayId)),
          );
        if (request.method === 'POST' || request.method === 'DELETE') {
          requireAdministrator(request, human);
          return secure(
            Response.json(
              await (
                request.method === 'POST' ? startDiscovery : cancelDiscovery
              )(env.DB, human.siteId, gatewayId),
            ),
          );
        }
        return secure(
          Response.json({ error: 'method_not_allowed' }, { status: 405 }),
        );
      }
      const configurationRoute = url.pathname.match(
        /^\/api\/gateways\/([A-Za-z0-9_-]{1,64})\/configuration$/,
      );
      if (configurationRoute) {
        if (human.role !== 'admin')
          throw new HttpError(403, 'administrator_required');
        const gatewayId = configurationRoute[1];
        if (request.method === 'GET')
          return secure(
            Response.json(
              await readGatewayConfiguration(env.DB, gatewayId, human.siteId),
            ),
          );
        if (request.method === 'PATCH') {
          requireAdministrator(request, human);
          return secure(
            Response.json(
              await updateGatewayConfiguration(
                env.DB,
                human.siteId,
                gatewayId,
                await readBoundedJson(request, 8192),
              ),
            ),
          );
        }
        return secure(
          Response.json(
            { error: 'method_not_allowed' },
            { status: 405, headers: { Allow: 'GET, PATCH' } },
          ),
        );
      }
      if (request.method !== 'GET' && request.method !== 'HEAD')
        return secure(
          Response.json(
            { error: 'method_not_allowed' },
            { status: 405, headers: { Allow: 'GET, HEAD' } },
          ),
        );
      if (url.pathname === '/api/history')
        return secure(
          Response.json(await getHistory(env.DB, human.siteId, url)),
        );
      if (url.pathname === '/api/current')
        return secure(Response.json(await getCurrent(env.DB, human.siteId)));
      if (url.pathname === '/api/me')
        return secure(Response.json({ email: human.email, role: human.role }));
      if (url.pathname.startsWith('/api/') || url.pathname.startsWith('/v1/'))
        return secure(Response.json({ error: 'not_found' }, { status: 404 }));
      return secure(await env.ASSETS.fetch(request));
    } catch (error) {
      if (error instanceof HttpError)
        return secure(
          Response.json({ error: error.code }, { status: error.status }),
        );
      return secure(
        Response.json({ error: 'service_unavailable' }, { status: 503 }),
      );
    }
  },
};
