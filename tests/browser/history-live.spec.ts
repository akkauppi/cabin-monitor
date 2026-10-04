import { test, expect } from '@playwright/test';
import fixture from '../../packages/contracts/fixtures/ingest-v1.json' with { type: 'json' };

for (const view of ['owner', 'family'] as const) {
  test(`${view} latest chart uses observation times, refreshes with readings and keeps a browsed interval fixed`, async ({
    page,
    request,
  }) => {
    const owner = 'http://127.0.0.1:8789';
    const current = await (await request.get('/api/current')).json();
    current.sensors = current.sensors.slice(0, 3);
    const base = Math.floor((Date.now() / 1000 - 3600) / 300) * 300;
    let server = base + 3606;
    let batch = 0;
    let currentRequests = 0;
    let failHistory = false;
    const requests: { from: number; to: number }[] = [];
    const lastAt = (index: number, offset: number) =>
      base + offset * 300 + (index === 0 ? -4 : 4);

    await page.clock.install({ time: new Date(server * 1000) });
    await page.route('**/api/current', async (route) => {
      currentRequests++;
      await route.fulfill({
        json: {
          ...current,
          server_time: server,
          sensors: current.sensors.map(
            (sensor: { id: number }, index: number) => {
              const offset = index === 2 ? 11 : 12 + batch;
              const at = lastAt(index, offset);
              return {
                ...sensor,
                interval_seconds: 300,
                received_at: at + 10,
                latest: {
                  ...fixture.records[0],
                  last_measurement_at: at,
                  window_start: base + offset * 300 - 295,
                  window_end: base + offset * 300 + 5,
                },
              };
            },
          ),
        },
      });
    });
    await page.route('**/api/history?*', async (route) => {
      const url = new URL(route.request().url());
      const index = current.sensors.findIndex(
        (s: { id: number }) => s.id === Number(url.searchParams.get('sensor')),
      );
      const from = Number(url.searchParams.get('from'));
      const to = Number(url.searchParams.get('to'));
      requests.push({ from, to });
      if (failHistory) return route.fulfill({ status: 503, body: '{}' });
      const points = Array.from(
        { length: index === 2 ? 1 : 2 + batch },
        (_, i) => {
          const offset = 11 + i;
          return {
            at: base + offset * 300,
            until: base + (offset + 1) * 300,
            temperature: 20 + i,
            temperature_min: 19 + i,
            temperature_max: 21 + i,
            humidity: 50,
            humidity_min: 49,
            humidity_max: 51,
            samples: 10,
            temperature_observed_at: lastAt(index, offset),
            humidity_observed_at: lastAt(index, offset),
            temperature_window_start: base + offset * 300 - 295,
            temperature_window_end: base + offset * 300 + 5,
            humidity_window_start: base + offset * 300 - 295,
            humidity_window_end: base + offset * 300 + 5,
          };
        },
      ).filter(
        (p) =>
          p.temperature_observed_at >= from && p.temperature_observed_at < to,
      );
      await route.fulfill({
        json: {
          sensor: current.sensors[index],
          from,
          to,
          bucket_seconds: 300,
          resolution: 'detail',
          first_available_at: base + 3300,
          points,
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
      await expect(page.locator('.history-series')).toHaveCount(3);
      await page.getByRole('button', { name: '1 h', exact: true }).click();
      await expect(page.locator('.history-series')).toHaveCount(3);
      const firstPoint = page
        .locator(
          `.history-series[data-sensor-id="${current.sensors[0].id}"] .chart-point`,
        )
        .last();
      await expect(firstPoint).toHaveAttribute('data-at', String(base + 3596));
      // Assert the actual SVG coordinate, not only metadata: a sample four
      // seconds before the boundary belongs near now, not five minutes left.
      const geometry = await firstPoint.evaluate((element) => {
        const point = element as SVGGraphicsElement;
        return {
          x: point.transform.baseVal.consolidate()!.matrix.e,
          width: point.ownerSVGElement!.viewBox.baseVal.width,
        };
      });
      expect(geometry.x).toBeCloseTo(
        58 + ((3596 - 7) / 3600) * (geometry.width - 86),
        3,
      );
      expect(requests.at(-1)!.to).toBe(server + 1);
      if (view === 'family')
        await page.locator('.history-details > summary').click();
      const values = page.locator('.history-value strong');
      await expect(values.nth(0)).toHaveText('21,0 °C');
      await expect(values.nth(1)).toHaveText('21,0 °C');
      // An actually missing interval must never borrow another interval's value.
      await expect(values.nth(2)).toHaveText('Ei mittausta');

      // The minute poll with identical readings should not re-query history.
      const unchanged = requests.length;
      const polled = currentRequests;
      server += 60;
      await page.clock.fastForward(60_000);
      await expect.poll(() => currentRequests).toBe(polled + 1);
      await expect(
        page.getByRole('button', { name: 'Päivitä mittaukset' }),
      ).toBeEnabled();
      expect(requests.length).toBe(unchanged);

      batch = 1;
      server += 240;
      await page.clock.fastForward(240_000);
      await expect(firstPoint).toHaveAttribute('data-at', String(base + 3896));
      await expect(values.nth(0)).toHaveText('22,0 °C');
      expect(requests.at(-1)!.to).toBe(server + 1);
      // Keep a deliberately inspected older point while new readings arrive.
      await page.getByLabel('Selaa mittauksia').focus();
      await page.keyboard.press('Home');
      await expect(values.nth(0)).toHaveText('20,0 °C');
      batch = 2;
      server += 300;
      await page.clock.fastForward(300_000);
      await expect(firstPoint).toHaveAttribute('data-at', String(base + 4196));
      await expect(values.nth(0)).toHaveText('20,0 °C');

      // A failed background history request is retried on the next current poll,
      // even if that poll reports the same latest measurements.
      failHistory = true;
      batch = 3;
      server += 300;
      await page.clock.fastForward(300_000);
      await expect(
        page.locator('.history-section [role="alert"]'),
      ).toBeVisible();
      failHistory = false;
      server += 60;
      await page.clock.fastForward(60_000);
      await expect(firstPoint).toHaveAttribute('data-at', String(base + 4496));
      await expect(page.locator('.history-section [role="alert"]')).toHaveCount(
        0,
      );

      await page.getByRole('button', { name: 'Edellinen ajanjakso' }).click();
      await expect(
        page.getByText('Ei mittauksia tällä ajanjaksolla', { exact: true }),
      ).toBeVisible();
      await expect(
        page.getByRole('button', { name: 'Nyt', exact: true }),
      ).toHaveAttribute('aria-pressed', 'false');
      const pinned = requests.length;
      const historicalPoll = currentRequests;
      batch = 4;
      server += 300;
      await page.clock.fastForward(300_000);
      await expect.poll(() => currentRequests).toBe(historicalPoll + 1);
      expect(requests.length).toBe(pinned);
      await page.getByRole('button', { name: 'Nyt', exact: true }).click();
      await expect(firstPoint).toHaveAttribute('data-at', String(base + 4796));
      await expect(
        page.getByRole('button', { name: 'Nyt', exact: true }),
      ).toHaveAttribute('aria-pressed', 'true');
      expect(requests.at(-1)!.to).toBe(server + 1);
      // If uploads stop, advance the live range periodically without making
      // up a new endpoint. A real outage must grow, not freeze the time axis.
      const beforeOutage = requests.length;
      server += 300;
      await page.clock.fastForward(300_000);
      await expect.poll(() => requests.length).toBe(beforeOutage + 3);
      await expect(firstPoint).toHaveAttribute('data-at', String(base + 4796));
      expect(requests.at(-1)!.to).toBe(server + 1);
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
