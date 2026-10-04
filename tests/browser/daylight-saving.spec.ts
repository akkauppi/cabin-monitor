import { test, expect } from '@playwright/test';
import fixture from '../../packages/contracts/fixtures/ingest-v1.json' with { type: 'json' };

for (const view of ['owner', 'family'] as const) {
  test(`${view} keeps both repeated Finnish hours distinct and ordered on a phone`, async ({
    page,
    request,
  }) => {
    const owner = 'http://127.0.0.1:8789';
    const current = await (await request.get('/api/current')).json();
    const sensor = current.sensors[0];
    const instants = ['2026-10-25T00:30:00Z', '2026-10-25T01:30:00Z'].map(
      (t) => Date.parse(t) / 1000,
    );
    const now = instants[1] + 60;
    await page.clock.install({ time: new Date(now * 1000) });
    await page.route('**/api/current', (route) =>
      route.fulfill({
        json: {
          ...current,
          server_time: now,
          sensors: [
            {
              ...sensor,
              received_at: now,
              latest: {
                ...fixture.records[0],
                last_measurement_at: instants[1],
                window_start: instants[1] - 298,
                window_end: instants[1] + 2,
              },
            },
          ],
        },
      }),
    );
    await page.route('**/api/history?*', (route) => {
      const url = new URL(route.request().url());
      return route.fulfill({
        json: {
          sensor,
          from: Number(url.searchParams.get('from')),
          to: Number(url.searchParams.get('to')),
          resolution: 'detail',
          bucket_seconds: 300,
          first_available_at: instants[0],
          points: instants.map((at, index) => ({
            at,
            until: at + 300,
            temperature: index ? 10 : -5,
            temperature_min: index ? 10 : -5,
            temperature_max: index ? 10 : -5,
            temperature_window_start: at - 298,
            temperature_window_end: at + 2,
            temperature_observed_at: at,
            humidity: 50,
            humidity_min: 50,
            humidity_max: 50,
            humidity_window_start: at - 298,
            humidity_window_end: at + 2,
            humidity_observed_at: at,
            samples: 1,
          })),
        },
      });
    });
    if (view === 'family')
      expect(
        (
          await request.patch(`${owner}/api/family`, {
            headers: { Origin: owner, 'X-Cabin-Request': '1' },
            data: { enabled: true },
          })
        ).ok(),
      ).toBe(true);
    try {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.goto(view === 'owner' ? owner : 'http://127.0.0.1:8790');
      const points = page.locator('.history-series .chart-point');
      await expect(points).toHaveCount(2);
      const positions = await points.evaluateAll((nodes) =>
        nodes.map((node) => ({
          at: Number(node.getAttribute('data-at')),
          x: (node as SVGGraphicsElement).transform.baseVal.consolidate()!
            .matrix.e,
        })),
      );
      expect(positions.map((p) => p.at)).toEqual(instants);
      expect(positions[1].x).toBeGreaterThan(positions[0].x);
      if (view === 'family')
        await page.locator('.history-details > summary').click();
      const slider = page.getByRole('slider', { name: 'Selaa mittauksia' });
      await slider.press('Home');
      await expect(slider).toHaveAttribute('aria-valuetext', /03\.30.*UTC\+3/);
      await expect(page.locator('.history-time')).toContainText('UTC+3');
      await expect(page.locator('.history-value strong')).toHaveText(
        /[−-]5,0 °C/,
      );
      await slider.press('End');
      await expect(slider).toHaveAttribute('aria-valuetext', /03\.30.*UTC\+2/);
      await expect(page.locator('.history-time')).toContainText('UTC+2');
      await expect(page.locator('.history-value strong')).toHaveText('10,0 °C');
      await page
        .getByRole('button', { name: 'Mittauksen lisätiedot', exact: false })
        .click();
      await expect(page.locator('.details')).toContainText('UTC+2');
      expect(
        await page.evaluate(
          () => document.documentElement.scrollWidth <= innerWidth,
        ),
      ).toBe(true);
    } finally {
      if (view === 'family')
        await request.patch(`${owner}/api/family`, {
          headers: { Origin: owner, 'X-Cabin-Request': '1' },
          data: { enabled: false },
        });
    }
  });
}
