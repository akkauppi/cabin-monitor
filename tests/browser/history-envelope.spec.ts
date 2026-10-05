import { test, expect } from '@playwright/test';
import { calendarDay } from '../../packages/backend/calendar';

for (const view of ['owner', 'family'] as const) {
  test(`${view} 30-day envelopes preserve extremes, gaps and partial days at responsive widths`, async ({
    page,
    request,
  }) => {
    const owner = 'http://127.0.0.1:8789';
    const current = await (await request.get('/api/current')).json();
    const now = Math.floor(Date.now() / 1000);
    const today = calendarDay(now, 'Europe/Helsinki');
    const sensors = current.sensors.slice(0, 5);
    sensors.forEach((s: { name: string }, i: number) => {
      s.name = ['Ulko', 'Tupa', 'Makuuhuone', 'Keittiö', 'Kuisti'][i];
    });
    await page.route('**/api/current', (route) =>
      route.fulfill({ json: { ...current, server_time: now, sensors } }),
    );
    const resolutions: (string | null)[] = [];
    const ranges: { from: number; to: number }[] = [];
    await page.route('**/api/history?*', (route) => {
      const url = new URL(route.request().url());
      const sensor = sensors.find(
        (s: { id: number }) => s.id === Number(url.searchParams.get('sensor')),
      );
      const index = sensors.indexOf(sensor);
      const daily = url.searchParams.get('resolution') === 'day';
      resolutions.push(url.searchParams.get('resolution'));
      ranges.push({
        from: Number(url.searchParams.get('from')),
        to: Number(url.searchParams.get('to')),
      });
      const points = Array.from({ length: 31 }, (_, i) => {
        const day = calendarDay(
          today.start - (30 - i) * 86400 + 3600,
          'Europe/Helsinki',
        );
        const mean =
          index === 0 ? 6 + 3 * Math.sin(i / 4) : 14 + index + Math.sin(i / 5);
        return {
          at: day.start,
          until: day.end,
          temperature: mean,
          temperature_min: mean - (index === 0 ? 8 : 1.5),
          temperature_max: mean + (index === 0 ? 7 : 1),
          humidity: 50,
          humidity_min: 40,
          humidity_max: 60,
          samples: 1000,
        };
      }).filter((_, i) => i !== 12 && i !== 13);
      return route.fulfill({
        json: {
          sensor,
          from: points[0].at,
          to: today.end,
          bucket_seconds: daily ? 86400 : 3600,
          resolution: daily ? 'day' : 'hour',
          first_available_at: points[0].at,
          points,
        },
      });
    });
    if (view === 'family') {
      const response = await request.patch(`${owner}/api/family`, {
        headers: { Origin: owner, 'X-Cabin-Request': '1' },
        data: { enabled: true },
      });
      expect(response.ok()).toBeTruthy();
    }
    await page.setViewportSize({ width: 1280, height: 1000 });
    await page.goto(view === 'family' ? 'http://127.0.0.1:8790' : owner);
    await page.getByRole('button', { name: '30 vrk', exact: true }).click();
    await expect(page.locator('.chart-summary')).toContainText(
      'Vuorokausikeskiarvo',
    );
    await expect(page.locator('.history-series')).toHaveCount(5);
    // Keep outside and one inside selected, then examine five-way overlap too.
    for (const sensor of sensors.slice(2))
      await page
        .getByRole('checkbox', { name: sensor.name, exact: true })
        .uncheck();
    await expect(page.locator('.history-series')).toHaveCount(2);
    expect(resolutions.slice(-2)).toEqual(['day', 'day']);
    for (const width of [1280, 768, 360]) {
      await page.setViewportSize({ width, height: 1000 });
      const chart = page.locator('.history-chart');
      const band = page
        .locator('.history-series')
        .first()
        .locator('.chart-band:not(.chart-partial)');
      expect((await band.getAttribute('d'))!.match(/M/g)).toHaveLength(2);
      expect(
        (await page
          .locator('.history-series')
          .first()
          .locator('.chart-line')
          .getAttribute('d'))!.match(/M/g),
      ).toHaveLength(2);
      await expect(page.locator('.chart-zero')).toBeAttached();
      await expect(page.locator('.chart-zero')).toHaveCSS(
        'stroke-width',
        '1.2px',
      );
      await expect(page.locator('.chart-summary')).toContainText(
        'tänään kesken',
      );
      expect(
        await page.evaluate(
          () => document.documentElement.scrollWidth <= window.innerWidth,
        ),
      ).toBeTruthy();
      const box = (await chart.boundingBox())!;
      await chart
        .locator('svg')
        .click({ position: { x: box.width - 29, y: 80 } });
      await expect(page.locator('.history-inspection')).toContainText(
        'Kuluva jakso · kesken',
      );
      await expect(page.locator('.history-value').first()).toContainText(
        'Jakson alin',
      );
      await chart.screenshot({
        path: `.local/history-30-day-${view}-${width}.png`,
      });
    }
    for (const sensor of sensors.slice(2))
      await page
        .getByRole('checkbox', { name: sensor.name, exact: true })
        .check();
    await expect(page.locator('.history-series')).toHaveCount(5);
    await page
      .locator('.history-chart')
      .screenshot({ path: `.local/history-30-day-${view}-five-sensors.png` });
    await page.getByRole('button', { name: 'Näytä päivän mittaukset' }).click();
    await expect(page.locator('.chart-summary')).toHaveCount(0);
    expect(ranges.at(-1)).toEqual({ from: today.start, to: now + 1 });
    expect(resolutions.at(-1)).toBeNull();
    // The week switches to days on a narrow plot, then returns to detailed
    // server-selected buckets when there is room, without changing its range.
    await page.getByRole('button', { name: '7 vrk', exact: true }).click();
    await expect(page.locator('.chart-summary')).toBeVisible();
    await page.setViewportSize({ width: 1280, height: 1000 });
    await expect(page.locator('.chart-summary')).toHaveCount(0);
  });
}

test('calendar-day inspection requests exact 23- and 25-hour Finnish days', async ({
  page,
  request,
}) => {
  const current = await (await request.get('/api/current')).json();
  const sensor = current.sensors[0];
  for (const date of ['2026-03-29T12:00:00Z', '2026-10-25T12:00:00Z']) {
    const day = calendarDay(Date.parse(date) / 1000, 'Europe/Helsinki');
    const now = day.end + 86400;
    await page.route('**/api/current', (route) =>
      route.fulfill({
        json: { ...current, server_time: now, sensors: [sensor] },
      }),
    );
    let query: URL | undefined;
    await page.route('**/api/history?*', (route) => {
      query = new URL(route.request().url());
      const daily = query.searchParams.get('resolution') === 'day';
      return route.fulfill({
        json: {
          sensor,
          from: day.start,
          to: day.end,
          bucket_seconds: daily ? 86400 : 300,
          resolution: daily ? 'day' : 'detail',
          first_available_at: day.start,
          points: [
            {
              at: day.start,
              until: day.end,
              temperature: 5,
              temperature_min: -3,
              temperature_max: 12,
              humidity: 50,
              humidity_min: 40,
              humidity_max: 60,
              samples: 200,
            },
          ],
        },
      });
    });
    await page.goto('http://127.0.0.1:8789');
    await page.getByRole('button', { name: '30 vrk', exact: true }).click();
    await expect(page.locator('.chart-summary')).toBeVisible();
    await page.getByRole('button', { name: 'Näytä päivän mittaukset' }).click();
    await expect(page.locator('.chart-summary')).toHaveCount(0);
    expect(Number(query!.searchParams.get('from'))).toBe(day.start);
    expect(Number(query!.searchParams.get('to'))).toBe(day.end);
    expect(day.end - day.start).toBe(
      date.includes('03-29') ? 23 * 3600 : 25 * 3600,
    );
    await page.unroute('**/api/current');
    await page.unroute('**/api/history?*');
  }
});
