import { test, expect } from '@playwright/test';
import { readFile } from 'node:fs/promises';
import { randomBytes } from 'node:crypto';
import fixture from '../../packages/contracts/fixtures/ingest-v1.json' with { type: 'json' };

test('five registered sensors, clear freshness, mobile layout and failed refresh', async ({
  page,
  request,
}) => {
  const token = (await readFile('.local/gateway-token', 'utf8')).trim();
  const registration = JSON.parse(
    await readFile('.local/registration.json', 'utf8'),
  );
  const now = Math.floor(Date.now() / 1000);
  const records = registration.sensor_ids.map(
    (sensor_id: string, i: number) => {
      const record = structuredClone(fixture.records[0]);
      const at = now - (i === 4 ? 900 : 0);
      return {
        ...record,
        record_id: randomBytes(16).toString('hex'),
        sensor_id,
        window_start: at - 60,
        window_end: at,
        last_measurement_at: at - 2,
        last_packet_at: at - 1,
      };
    },
  );
  const ingest = await request.post('http://127.0.0.1:8788/v1/ingest', {
    headers: { Authorization: `Bearer ${token}` },
    data: { ...fixture, records },
  });
  expect(ingest.status()).toBe(200);
  expect((await ingest.json()).acknowledged).toHaveLength(5);
  await page.goto('/');
  await expect(
    page.getByRole('heading', { name: 'Demonstration cabin' }),
  ).toBeVisible();
  await expect(page.locator('.sensor-card')).toHaveCount(5);
  await expect(
    page.locator('.badge.good').filter({ hasText: 'Tuore' }),
  ).toHaveCount(4);
  await expect(
    page
      .locator('.sensor-card')
      .last()
      .getByText('Vanhentunut', { exact: false }),
  ).toBeVisible();
  await page
    .getByRole('button', { name: 'Mittauksen lisätiedot' })
    .first()
    .click();
  await expect(page.getByText('2977 mV')).toBeVisible();
  await expect(
    page.getByText('Saapunut palveluun', { exact: true }),
  ).toBeVisible();
  await page.screenshot({
    path: '.local/dashboard-desktop.png',
    fullPage: true,
  });
  await page.setViewportSize({ width: 390, height: 844 });
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth,
    ),
  ).toBe(true);
  await page.screenshot({
    path: '.local/dashboard-mobile.png',
    fullPage: true,
  });
  await page.route('**/api/current', (route) =>
    route.fulfill({
      status: 503,
      contentType: 'application/json',
      body: '{"error":"unavailable"}',
    }),
  );
  await page.getByRole('button', { name: 'Päivitä mittaukset' }).click();
  await expect(page.getByRole('alert')).toContainText('Tallennettu näkymä');
  await expect(page.getByRole('alert')).toContainText('vanhentuneita');
  await expect(page.locator('.sensor-card')).toHaveCount(5);
});

test('human host cannot ingest and client email headers do not choose a role', async ({
  request,
}) => {
  const forbidden = await request.post('/api/sensors', {
    headers: { 'Cf-Access-Authenticated-User-Email': 'owner@example.invalid' },
    data: { name: 'changed' },
  });
  expect(forbidden.status()).toBe(405);
  const me = await request.get('/api/me', {
    headers: { 'Cf-Access-Authenticated-User-Email': 'owner@example.invalid' },
  });
  expect(await me.json()).toMatchObject({
    role: 'viewer',
    email: 'viewer@example.invalid',
  });
  expect((await request.get('/v1/ingest')).status()).toBe(404);
  expect(
    (await request.get('/api/gateways/gateway-demo/configuration')).status(),
  ).toBe(403);
  expect(
    (await request.get('/api/gateways/gateway-demo/discovery')).status(),
  ).toBe(403);
  expect(
    (await request.post('/api/gateways/gateway-demo/discovery')).status(),
  ).toBe(403);
});

test('owner configures four sensors and stale edits cannot overwrite another save', async ({
  page,
  request,
}) => {
  const origin = 'http://127.0.0.1:8789';
  const endpoint = `${origin}/api/gateways/gateway-demo/configuration`;
  const original = await (await request.get(endpoint)).json();
  const mutationHeaders = { Origin: origin, 'X-Cabin-Request': '1' };
  try {
    await page.goto(origin);
    await page
      .getByRole('button', { name: 'Asetukset: gateway-demo', exact: true })
      .click();
    await expect(page.getByLabel('Nimi 1', { exact: true })).toBeVisible();
    await expect(
      page.getByRole('button', {
        name: 'Etsi lähellä olevat anturit',
        exact: true,
      }),
    ).toBeDisabled();
    await page
      .getByRole('button', {
        name: 'Poista anturi 5 tältä laitteelta',
        exact: true,
      })
      .click();
    await page.getByLabel('Nimi 1', { exact: true }).fill('Living room');
    await page
      .getByText('Varoitukset ja järjestys', { exact: true })
      .first()
      .click();
    await page
      .getByLabel('Lämpötilan alaraja 1 (°C)', { exact: true })
      .fill('5');
    await page.getByText('Mittausväli', { exact: true }).click();
    await page
      .getByRole('combobox', {
        name: 'Lähetys- ja historiaväli',
        exact: true,
      })
      .selectOption('60');
    expect(
      await page.locator('.configuration-editor form').evaluate((form) =>
        Array.from((form as HTMLFormElement).elements)
          .filter(
            (element) =>
              element instanceof HTMLInputElement && !element.validity.valid,
          )
          .map((element) => ({
            value: (element as HTMLInputElement).value,
            message: (element as HTMLInputElement).validationMessage,
          })),
      ),
    ).toEqual([]);
    await page
      .getByRole('button', { name: 'Tallenna asetukset', exact: true })
      .click();
    await expect(page.locator('.configuration-success')).toContainText(
      'Tallennettu palveluun',
    );
    await expect(page.locator('.sensor-card')).toHaveCount(4);
    await expect(
      page.getByText('Mittausväli: 1 minuutti', { exact: true }),
    ).toBeVisible();
    const stored = await (await request.get(endpoint)).json();
    expect(stored.sensors).toHaveLength(4);
    expect(stored.sensors[0]).toMatchObject({
      name: 'Living room',
      low_temperature_c: 5,
    });
    expect(stored.measurement_interval_seconds).toBe(60);
    await page.setViewportSize({ width: 390, height: 844 });
    expect(
      await page.evaluate(
        () => document.documentElement.scrollWidth <= innerWidth,
      ),
    ).toBe(true);
    await page.screenshot({
      path: '.local/dashboard-admin-mobile.png',
      fullPage: true,
    });

    const changed = await request.patch(endpoint, {
      headers: mutationHeaders,
      data: {
        expected_version: stored.version,
        measurement_interval_seconds: 300,
        upload_interval_seconds: 300,
        sensors: stored.sensors,
      },
    });
    expect(changed.status()).toBe(200);
    await page.getByLabel('Nimi 1', { exact: true }).fill('Unsubmitted name');
    await page
      .getByRole('button', { name: 'Tallenna asetukset', exact: true })
      .click();
    await expect(page.getByRole('alert')).toContainText('muutettu muualla');
    await expect(page.getByLabel('Nimi 1', { exact: true })).toHaveValue(
      'Unsubmitted name',
    );
    await expect(
      page.getByRole('button', { name: 'Tallenna asetukset', exact: true }),
    ).toBeDisabled();
    await page
      .getByRole('button', { name: 'Lataa uusimmat asetukset', exact: true })
      .click();
    await expect(page.getByLabel('Nimi 1', { exact: true })).toHaveValue(
      'Living room',
    );
    await expect(
      page.getByRole('combobox', {
        name: 'Lähetys- ja historiaväli',
        exact: true,
      }),
    ).toHaveValue('300');
  } finally {
    const current = await (await request.get(endpoint)).json();
    const restored = await request.patch(endpoint, {
      headers: mutationHeaders,
      data: {
        expected_version: current.version,
        measurement_interval_seconds: original.measurement_interval_seconds,
        upload_interval_seconds: original.upload_interval_seconds,
        sensors: original.sensors,
      },
    });
    expect(restored.status()).toBe(200);
  }
});

test('owner discovers and names a tag on mobile without entering its ID', async ({
  page,
  request,
}) => {
  const origin = 'http://127.0.0.1:8789';
  const endpoint = `${origin}/api/gateways/gateway-demo/configuration`;
  const discovery = `${origin}/api/gateways/gateway-demo/discovery`;
  const original = await (await request.get(endpoint)).json();
  const headers = { Origin: origin, 'X-Cabin-Request': '1' };
  const token = (await readFile('.local/gateway-token', 'utf8')).trim();
  try {
    expect(
      (
        await request.post(discovery, { headers: { 'X-Cabin-Request': '1' } })
      ).status(),
    ).toBe(403);
    await page.setViewportSize({ width: 390, height: 844 });
    await page.goto(origin);
    await page
      .getByRole('button', { name: 'Asetukset: gateway-demo', exact: true })
      .click();
    await page
      .getByRole('button', {
        name: 'Poista anturi 5 tältä laitteelta',
        exact: true,
      })
      .click();
    await expect(page.getByLabel('Sensor ID 1', { exact: true })).toHaveCount(
      0,
    );
    await page
      .getByRole('button', { name: 'Etsi lähellä olevat anturit', exact: true })
      .click();
    await expect(
      page.getByText('Odotetaan laitetta.', { exact: false }),
    ).toBeVisible();
    const command = await request.post('http://127.0.0.1:8788/v1/discovery', {
      headers: { Authorization: `Bearer ${token}` },
      data: {
        schema_version: 1,
        request_id: null,
        finished: false,
        candidates: [],
      },
    });
    expect(command.status()).toBe(200);
    const id = (await command.json()).discovery.request_id;
    const reported = await request.post('http://127.0.0.1:8788/v1/discovery', {
      headers: { Authorization: `Bearer ${token}` },
      data: {
        schema_version: 1,
        request_id: id,
        finished: false,
        candidates: [
          {
            sensor_id: original.sensors[0].sensor_id,
            temperature_c: 22.8,
            humidity_pct: 41.5,
            rssi_dbm: -50,
            last_packet_age_ms: 20,
          },
          {
            sensor_id: original.sensors[4].sensor_id,
            temperature_c: 8.2,
            humidity_pct: 68.1,
            rssi_dbm: -71,
            last_packet_age_ms: 200,
          },
        ],
      },
    });
    expect(reported.status()).toBe(200);
    await expect(
      page.getByRole('button', { name: 'Anturi 1 lisätty', exact: true }),
    ).toBeDisabled();
    await expect(page.getByText('8,2 °C', { exact: false })).toBeVisible();
    await page
      .getByRole('button', { name: 'Lisää anturi 2', exact: true })
      .click();
    await page.getByLabel('Nimi 5', { exact: true }).fill('Sisällä');
    await page
      .getByRole('button', { name: 'Tallenna asetukset', exact: true })
      .click();
    await expect(page.locator('.configuration-success')).toContainText(
      'Tallennettu palveluun',
    );
    const saved = await (await request.get(endpoint)).json();
    expect(saved.sensors[4]).toMatchObject({
      sensor_id: original.sensors[4].sensor_id,
      name: 'Sisällä',
    });
    expect(
      await page.evaluate(
        () => document.documentElement.scrollWidth <= innerWidth,
      ),
    ).toBe(true);
    await page.screenshot({
      path: '.local/discovery-mobile.png',
      fullPage: true,
    });
  } finally {
    await request.delete(discovery, { headers });
    const current = await (await request.get(endpoint)).json();
    expect(
      (
        await request.patch(endpoint, {
          headers,
          data: {
            expected_version: current.version,
            measurement_interval_seconds: original.measurement_interval_seconds,
            upload_interval_seconds: original.upload_interval_seconds,
            sensors: original.sensors,
          },
        })
      ).status(),
    ).toBe(200);
  }
});

test('Finnish family link shows explorable history without sign-in and owner can disable it', async ({
  page,
  context,
  request,
}) => {
  const token = (await readFile('.local/gateway-token', 'utf8')).trim();
  const registration = JSON.parse(
    await readFile('.local/registration.json', 'utf8'),
  );
  const now = Math.floor(Date.now() / 1000);
  const records = Array.from({ length: 12 }, (_, i) => {
    const at = now - (12 - i) * 300,
      temperature = 20 + i / 10;
    return {
      ...structuredClone(fixture.records[0]),
      record_id: randomBytes(16).toString('hex'),
      sensor_id: registration.sensor_ids[0],
      window_start: at - 60,
      window_end: at,
      last_measurement_at: at - 2,
      last_packet_at: at - 1,
      measurement_count: 1,
      temperature: {
        count: 1,
        sum: temperature,
        min: temperature,
        max: temperature,
      },
      humidity: { count: 1, sum: 50, min: 50, max: 50 },
      latest: {
        ...fixture.records[0].latest,
        temperature_c: temperature,
        humidity_pct: 50,
      },
    };
  });
  expect(
    (
      await request.post('http://127.0.0.1:8788/v1/ingest', {
        headers: { Authorization: `Bearer ${token}` },
        data: { ...fixture, records },
      })
    ).status(),
  ).toBe(200);
  await page.goto('http://127.0.0.1:8789');
  const toggle = page.getByLabel('Salli katselu ilman kirjautumista');
  await expect(toggle).toBeEnabled();
  await expect(toggle).not.toBeChecked();
  expect(
    (await request.get('http://127.0.0.1:8790/api/current')).status(),
  ).toBe(403);
  await toggle.check();
  await expect(
    page.getByRole('button', { name: 'Kopioi linkki' }),
  ).toBeVisible();
  const family = await context.newPage();
  try {
    await family.setViewportSize({ width: 390, height: 844 });
    await family.goto('http://127.0.0.1:8790');
    await expect(family.locator('html')).toHaveAttribute('lang', 'fi');
    await expect(family.locator('.sensor-card')).toHaveCount(5);
    await expect(
      family.getByRole('heading', { name: 'Mökin olosuhteet', exact: true }),
    ).toBeAttached();
    await expect(family).not.toHaveTitle(/Demonstration cabin/);
    const publicData = await (
      await request.get('http://127.0.0.1:8790/api/current')
    ).json();
    expect(publicData.site).toEqual({
      name: 'Mökin olosuhteet',
      timezone: 'Europe/Helsinki',
    });
    expect(JSON.stringify(publicData)).not.toContain('Demonstration cabin');
    expect(
      (
        await request.get('http://127.0.0.1:8790/manifest.webmanifest')
      ).status(),
    ).toBe(200);
    const install = family.getByRole('button', {
      name: 'Lisää aloitusnäyttöön',
      exact: true,
    });
    await expect(install).not.toBeVisible();
    await expect(family.locator('.sensor-card .badge.good')).toHaveCount(0);
    await expect(family.locator('.history-inspection')).not.toBeVisible();
    await expect(family.locator('.chart-help .field-help')).not.toBeVisible();
    await expect(family.locator('.sensor-card .quality')).toHaveCount(0);
    await expect(family.locator('.history-series')).toHaveCount(5);
    await family.screenshot({
      path: '.local/family-simple-mobile.png',
      fullPage: true,
    });
    const menu = family.locator('.view-menu > summary');
    await menu.press('Enter');
    await expect(install).toBeVisible();
    await install.click();
    await expect(
      family.getByRole('region', { name: 'Aloitusnäyttöön lisäämisen ohje' }),
    ).toBeVisible();
    await family.getByRole('button', { name: 'Sulje ohje' }).click();
    await menu.press('Enter');
    await expect(install).not.toBeVisible();
    const sensorDetails = family
      .getByRole('button', { name: /Mittauksen lisätiedot/ })
      .first();
    await sensorDetails.press('Enter');
    await expect(family.locator('.sensor-card .details')).toBeVisible();
    await sensorDetails.press('Enter');
    await expect(
      family.getByRole('heading', { name: 'Historia', exact: true }),
    ).toBeVisible();
    await expect(family.locator('.history-chart svg')).toBeVisible();
    await expect(
      family.getByRole('button', { name: /Asetukset:/ }),
    ).toHaveCount(0);
    await family.getByRole('button', { name: 'Vuosi', exact: true }).click();
    await family.locator('.chart-help > summary').click();
    await expect(
      family.getByText('Tarkkuus: vuorokausi', { exact: false }),
    ).toBeVisible();
    await expect(family.locator('.history-series')).toHaveCount(5);
    await family.getByRole('button', { name: '24 h', exact: true }).click();
    await family.getByRole('button', { name: 'Kosteus', exact: true }).click();
    await family.locator('.history-details > summary').press('Enter');
    await expect(family.locator('.history-value strong').first()).toContainText(
      '%',
    );
    await family.getByLabel('Selaa mittauksia').focus();
    await family.keyboard.press('ArrowLeft');
    await family.getByRole('button', { name: '7 vrk', exact: true }).click();
    await family.locator('.chart-help > summary').click();
    await expect(
      family.getByText('Tarkkuus: vuorokausi', { exact: false }),
    ).toBeVisible();
    await family
      .getByRole('button', { name: 'Edellinen ajanjakso', exact: true })
      .click();
    await expect(
      family.getByRole('heading', { name: 'Ei mittauksia tällä ajanjaksolla' }),
    ).toBeVisible();
    await family.getByRole('button', { name: 'Nyt', exact: true }).click();
    await expect(family.locator('.history-chart svg')).toBeVisible();
    expect(
      await family.evaluate(
        () => document.documentElement.scrollWidth <= innerWidth,
      ),
    ).toBe(true);
    await family.getByRole('button', { name: '1 h', exact: true }).click();
    await expect(family.locator('.history-chart svg')).toBeVisible();
    if (
      (await family.locator('.history-details').getAttribute('open')) !== null
    )
      await family.locator('.history-details > summary').click();
    await expect(family.locator('.history-inspection')).not.toBeVisible();
    await family
      .locator('.history-chart svg')
      .click({ position: { x: 120, y: 70 } });
    await expect(family.locator('.history-inspection')).toBeVisible();
    await expect(family.locator('.history-value strong').first()).toContainText(
      '50,0',
    );
    await family.screenshot({
      path: '.local/family-history-mobile.png',
      fullPage: true,
    });
    await family.setViewportSize({ width: 1280, height: 900 });
    await family.screenshot({
      path: '.local/family-design-desktop.png',
      fullPage: true,
    });
    await toggle.uncheck();
    await expect(
      page.getByText('Katselulinkki on poistettu käytöstä.'),
    ).toBeVisible();
    expect(
      (await request.get('http://127.0.0.1:8790/api/current')).status(),
    ).toBe(403);
    expect(
      (
        await request.get('http://127.0.0.1:8790/manifest.webmanifest')
      ).status(),
    ).toBe(403);
    await family.reload();
    await expect(
      family.getByText('Katselulinkki ei ole käytössä.', { exact: false }),
    ).toBeVisible();
  } finally {
    await family.close();
    await request.patch('http://127.0.0.1:8789/api/family', {
      headers: { Origin: 'http://127.0.0.1:8789', 'X-Cabin-Request': '1' },
      data: { enabled: false },
    });
  }
});

test('comparison uses one scale and time, shows gaps, remembers selections and reports partial failure', async ({
  page,
  request,
}) => {
  const current = await (await request.get('/api/current')).json();
  const sensors: { id: number; name: string }[] = current.sensors;
  const now = Math.floor(Date.now() / 1000);
  const base = Math.floor((now - 1200) / 300) * 300;
  let failSecond = false;
  const requests: { sensor: number; from: number; to: number }[] = [];
  await page.route('**/api/history?*', async (route) => {
    const url = new URL(route.request().url());
    const id = Number(url.searchParams.get('sensor'));
    const from = Number(url.searchParams.get('from')),
      to = Number(url.searchParams.get('to'));
    requests.push({ sensor: id, from, to });
    if (failSecond && id === sensors[1].id)
      return route.fulfill({ status: 503, body: '{}' });
    const readings =
      id === sensors[0].id
        ? [
            [0, -4],
            [1, -2],
            [2, 0],
          ]
        : id === sensors[1].id
          ? [
              [0, 0],
              [2, 8],
            ]
          : [];
    await route.fulfill({
      json: {
        sensor: sensors.find((s) => s.id === id),
        from,
        to,
        bucket_seconds: 300,
        resolution: 'detail',
        first_available_at: base,
        points: readings.map(([offset, temperature]) => ({
          at: base + offset * 300,
          until: base + (offset + 1) * 300,
          temperature,
          temperature_min: temperature - 0.5,
          temperature_max: temperature + 0.5,
          humidity: 50,
          humidity_min: 49,
          humidity_max: 51,
          samples: 10,
        })),
      },
    });
  });
  await page.setViewportSize({ width: 390, height: 844 });
  await page.goto('/');
  await expect(page.locator('.history-sensors input:checked')).toHaveCount(5);
  await expect(page.locator('.history-series')).toHaveCount(5);
  expect(
    new Set(requests.slice(0, 5).map((r) => `${r.from}:${r.to}`)).size,
  ).toBe(1);
  for (const sensor of sensors.slice(2))
    await page.getByLabel(sensor.name, { exact: true }).uncheck();
  await page.getByRole('button', { name: '1 h', exact: true }).click();
  await expect(page.locator('.history-series')).toHaveCount(2);
  const outdoor = page.locator(
    `.history-series[data-sensor-id="${sensors[0].id}"]`,
  );
  const indoor = page.locator(
    `.history-series[data-sensor-id="${sensors[1].id}"]`,
  );
  const outdoorValue = page.locator(
    `.history-value[data-sensor-id="${sensors[0].id}"]`,
  );
  const indoorValue = page.locator(
    `.history-value[data-sensor-id="${sensors[1].id}"]`,
  );
  // Equal values in different series must have exactly the same vertical position.
  expect(
    await outdoor
      .locator('.chart-point')
      .last()
      .evaluate((p) => (p as SVGGraphicsElement).getCTM()!.f),
  ).toBe(
    await indoor
      .locator('.chart-point')
      .first()
      .evaluate((p) => (p as SVGGraphicsElement).getCTM()!.f),
  );
  expect(
    (await indoor.locator('.chart-line').getAttribute('d'))!.match(/M/g),
  ).toHaveLength(2);
  expect(
    (await outdoor.locator('.chart-line').getAttribute('d'))!.match(/M/g),
  ).toHaveLength(1);
  const colors = await page
    .locator('.history-series .chart-line')
    .evaluateAll((paths) => paths.map((p) => getComputedStyle(p).stroke));
  expect(colors[0]).not.toBe(colors[1]);
  await expect(page.locator('.chart-zero')).toBeAttached();
  await expect(page.locator('.chart-zero')).toHaveCSS('stroke-width', '1.2px');
  await page.getByLabel('Selaa mittauksia').focus();
  await page.keyboard.press('Home');
  await expect(outdoorValue.locator('strong')).toHaveText('−4,0 °C');
  await expect(indoorValue.locator('strong')).toHaveText('0,0 °C');
  await page.keyboard.press('ArrowRight');
  await expect(outdoorValue.locator('strong')).toHaveText('−2,0 °C');
  await expect(indoorValue.locator('strong')).toHaveText('Ei mittausta');
  await expect(outdoorValue.locator('.period-extremes')).toContainText(
    'alin −4,5',
  );
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth,
    ),
  ).toBe(true);
  await page
    .locator('.history-section')
    .screenshot({ path: '.local/comparison-mobile.png' });
  await page.setViewportSize({ width: 1280, height: 900 });
  await page
    .locator('.history-section')
    .screenshot({ path: '.local/comparison-desktop.png' });
  await page.getByLabel(sensors[0].name, { exact: true }).uncheck();
  await expect(page.locator('.history-series')).toHaveCount(1);
  await page.reload();
  await expect(
    page.getByLabel(sensors[0].name, { exact: true }),
  ).not.toBeChecked();
  await expect(page.locator('.history-series')).toHaveCount(1);
  expect(
    await indoor
      .locator('.chart-line')
      .evaluate((p) => getComputedStyle(p).stroke),
  ).toBe(colors[1]);
  await page.getByLabel(sensors[0].name, { exact: true }).check();
  await expect(page.locator('.history-series')).toHaveCount(2);
  failSecond = true;
  await page.getByRole('button', { name: 'Nyt', exact: true }).click();
  await expect(page.locator('.history-section [role="alert"]')).toContainText(
    sensors[1].name,
  );
  await expect(page.locator('.history-series')).toHaveCount(1);
  failSecond = false;
  await page
    .getByRole('button', { name: 'Yritä uudelleen', exact: true })
    .click();
  await expect(page.locator('.history-series')).toHaveCount(2);
  for (const sensor of sensors.slice(0, 2))
    await page.getByLabel(sensor.name, { exact: true }).uncheck();
  await expect(
    page.getByText('Valitse vähintään yksi anturi.', { exact: false }),
  ).toBeVisible();
});

for (const view of ['owner', 'family'] as const) {
  test(`${view} chart connects collection windows across bucket jitter but preserves actual and metric-specific gaps`, async ({
    page,
    request,
  }) => {
    const owner = 'http://127.0.0.1:8789';
    const current = await (await request.get('/api/current')).json();
    const sensor = current.sensors[0];
    const base = Math.floor((Date.now() / 1000 - 1800) / 300) * 300;
    await page.route('**/api/history?*', async (route) => {
      const url = new URL(route.request().url());
      const id = Number(url.searchParams.get('sensor'));
      await route.fulfill({
        json: {
          sensor: current.sensors.find((s: { id: number }) => s.id === id),
          from: Number(url.searchParams.get('from')),
          to: Number(url.searchParams.get('to')),
          bucket_seconds: 300,
          resolution: 'detail',
          first_available_at: base,
          points:
            id === sensor.id
              ? [
                  [0, -295, 305, 5],
                  [600, 305, 605, 605],
                  [900, 800, 1000, 1000],
                ].map(([offset, start, end, humidityEnd]) => ({
                  at: base + offset,
                  until: base + offset + 300,
                  temperature: 10,
                  temperature_min: 9,
                  temperature_max: 11,
                  humidity: 50,
                  humidity_min: 49,
                  humidity_max: 51,
                  samples: 10,
                  temperature_window_start: base + start,
                  temperature_window_end: base + end,
                  humidity_window_start: base + start,
                  humidity_window_end: base + humidityEnd,
                }))
              : [],
        },
      });
    });
    if (view === 'family') {
      const response = await request.patch(`${owner}/api/family`, {
        headers: { Origin: owner, 'X-Cabin-Request': '1' },
        data: { enabled: true },
      });
      expect(response.ok()).toBe(true);
    }
    try {
      await page.setViewportSize({ width: 390, height: 844 });
      await page.goto(view === 'owner' ? owner : 'http://127.0.0.1:8790');
      await page.getByRole('button', { name: '1 h', exact: true }).click();
      const line = page.locator(
        `.history-series[data-sensor-id="${sensor.id}"] .chart-line`,
      );
      await expect(line).toBeAttached();
      // No invented point in the empty bucket. The first two windows connect;
      // the third remains separated even though its chart bucket is adjacent.
      await expect(
        page.locator(
          `.history-series[data-sensor-id="${sensor.id}"] .chart-point`,
        ),
      ).toHaveCount(3);
      expect((await line.getAttribute('d'))!.match(/[ML]/g)).toEqual([
        'M',
        'L',
        'M',
      ]);
      await page.getByRole('button', { name: 'Kosteus', exact: true }).click();
      expect((await line.getAttribute('d'))!.match(/[ML]/g)).toEqual([
        'M',
        'M',
        'M',
      ]);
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

test('freshness uses server time and five-minute delivery cadence while retaining genuinely old warnings', async ({
  page,
  request,
}) => {
  const current = await (await request.get('/api/current')).json();
  const server = Math.floor(Date.now() / 1000);
  current.server_time = server;
  for (const [i, sensor] of current.sensors.entries()) {
    sensor.interval_seconds = 300;
    sensor.latest.last_measurement_at = server - [360, 480, 900, -60, 60][i];
    sensor.received_at = server;
  }
  // A phone clock a day ahead must not make cloud-synchronized readings stale.
  await page.clock.install({ time: new Date((server + 86400) * 1000) });
  await page.route('**/api/current', (route) =>
    route.fulfill({ json: current }),
  );
  await page.goto('/');
  const cards = page.locator('.sensor-card');
  await expect(cards.nth(0).locator('.badge')).toContainText('Tuore');
  await expect(cards.nth(0)).toContainText('6 min sitten');
  await expect(cards.nth(1).locator('.badge')).toContainText(
    'Odottaa päivitystä',
  );
  await expect(cards.nth(2).locator('.badge')).toContainText('Vanhentunut');
  await expect(cards.nth(3).locator('.badge')).toContainText('Kello edellä');
  await expect(cards.nth(4).locator('.badge')).toContainText('Tuore');
  await expect(page.locator('.history-chart svg')).toBeVisible();
  const owner = 'http://127.0.0.1:8789';
  const familySetting = (enabled: boolean) =>
    request.patch(`${owner}/api/family`, {
      headers: { Origin: owner, 'X-Cabin-Request': '1' },
      data: { enabled },
    });
  expect((await familySetting(true)).ok()).toBe(true);
  try {
    await page.goto('http://127.0.0.1:8790');
    await expect(page.locator('.family-view')).toBeVisible();
    // Simplification must hide only the redundant healthy label, never an
    // old/future measurement warning or a failed refresh of cached readings.
    await expect(cards.nth(0).locator('.badge')).toHaveCount(0);
    await expect(cards.nth(0).locator('.detail-toggle')).toContainText(
      '6 min sitten',
    );
    await expect(cards.nth(1).locator('.badge')).toContainText(
      'Odottaa päivitystä',
    );
    await expect(cards.nth(2).locator('.badge')).toContainText('Vanhentunut');
    await expect(cards.nth(3).locator('.badge')).toContainText('Kello edellä');
    await expect(cards.nth(4).locator('.badge')).toHaveCount(0);
    await page.route('**/api/current', (route) =>
      route.fulfill({ status: 503, json: { error: 'unavailable' } }),
    );
    await page.getByRole('button', { name: 'Päivitä mittaukset' }).click();
    await expect(page.getByRole('alert')).toContainText('vanhentuneita');
    await expect(cards).toHaveCount(5);
  } finally {
    await familySetting(false);
  }
});

test('home-screen installation has a valid manifest and only prompts after a click, with a manual fallback', async ({
  page,
  request,
}) => {
  await page.setViewportSize({ width: 390, height: 844 });
  await page.goto('/');
  const button = page.getByRole('button', {
    name: 'Lisää aloitusnäyttöön',
    exact: true,
  });
  await expect(button).toBeVisible();
  await expect(page.locator('link[rel="manifest"]')).toHaveAttribute(
    'crossorigin',
    'use-credentials',
  );
  const response = await request.get('/manifest.webmanifest');
  expect(response.status()).toBe(200);
  expect(response.headers()['content-type']).toContain(
    'application/manifest+json',
  );
  expect(response.headers()['content-security-policy']).toContain(
    "manifest-src 'self'",
  );
  const manifest = await response.json();
  expect(manifest).toMatchObject({
    name: 'Mökkimittari',
    start_url: '/',
    scope: '/',
    display: 'standalone',
  });
  expect(JSON.stringify(manifest)).not.toContain('Demonstration cabin');
  for (const size of [192, 512]) {
    const icon = manifest.icons.find(
      (i: { sizes: string }) => i.sizes === `${size}x${size}`,
    );
    expect(icon).toBeTruthy();
    const resource = await request.get(icon.src);
    expect(resource.status()).toBe(200);
    const png = await resource.body();
    expect(png.subarray(1, 4).toString()).toBe('PNG');
    expect(png.readUInt32BE(16)).toBe(size);
    expect(png.readUInt32BE(20)).toBe(size);
  }
  await page.evaluate(() => {
    const state = window as Window & { promptCalls?: number };
    state.promptCalls = 0;
    const event = new Event('beforeinstallprompt', { cancelable: true });
    Object.assign(event, {
      prompt: async () => {
        state.promptCalls!++;
        return { outcome: 'dismissed' };
      },
    });
    window.dispatchEvent(event);
  });
  expect(
    await page.evaluate(
      () => (window as Window & { promptCalls?: number }).promptCalls,
    ),
  ).toBe(0);
  await button.click();
  expect(
    await page.evaluate(
      () => (window as Window & { promptCalls?: number }).promptCalls,
    ),
  ).toBe(1);
  const help = page.getByRole('region', {
    name: 'Aloitusnäyttöön lisäämisen ohje',
  });
  await expect(help).toContainText('Vahvista lisäys selaimessa.');
  await page.getByRole('button', { name: 'Sulje ohje', exact: true }).click();
  await button.click();
  await expect(help).toBeVisible();
  expect(
    await page.evaluate(
      () => (window as Window & { promptCalls?: number }).promptCalls,
    ),
  ).toBe(1);
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth,
    ),
  ).toBe(true);
  await page.screenshot({
    path: '.local/install-help-mobile.png',
    fullPage: true,
  });
  await page.evaluate(() => window.dispatchEvent(new Event('appinstalled')));
  await expect(button).toHaveCount(0);
});

test('owner previews and confirms cleanup while summaries remain explorable from the family view', async ({
  page,
  request,
}) => {
  const owner = 'http://127.0.0.1:8789';
  const family = 'http://127.0.0.1:8790';
  const current = await (await request.get(`${owner}/api/current`)).json();
  const sensor = current.sensors[0];
  const token = (await readFile('.local/gateway-token', 'utf8')).trim();
  const at = Math.floor(Date.now() / 1000) - 2 * 86400;
  const record = {
    ...structuredClone(fixture.records[0]),
    record_id: randomBytes(16).toString('hex'),
    sensor_id: sensor.external_id,
    window_start: at - 60,
    window_end: at,
    last_measurement_at: at - 2,
    last_packet_at: at - 1,
  };
  const currentAt = Math.floor(Date.now() / 1000);
  const latestRecord = {
    ...record,
    record_id: randomBytes(16).toString('hex'),
    window_start: currentAt - 60,
    window_end: currentAt,
    last_measurement_at: currentAt - 2,
    last_packet_at: currentAt - 1,
  };
  expect(
    (
      await request.post('http://127.0.0.1:8788/v1/ingest', {
        headers: { Authorization: `Bearer ${token}` },
        data: { ...fixture, records: [record, latestRecord] },
      })
    ).status(),
  ).toBe(200);
  await page.setViewportSize({ width: 390, height: 844 });
  await page.goto(owner);
  const panel = page.getByRole('region', { name: 'Historia ja tallennustila' });
  await expect(panel).toContainText('5 vuotta');
  await expect(panel).toContainText('10 vuotta');
  await panel.getByText('Vapauta tallennustilaa', { exact: true }).click();
  await panel.getByLabel('Säilytä tarkkaa historiaa').selectOption('1');
  await expect(panel.locator('.cleanup-preview')).toContainText(
    'Poistettavissa 1 tarkkaa',
  );
  const before = await (
    await request.get(`${owner}/api/storage?days=1`)
  ).json();
  await panel
    .getByRole('button', { name: 'Vapauta tilaa', exact: true })
    .click();
  await expect(
    panel.getByRole('group', { name: 'Vahvista historian siivous' }),
  ).toBeVisible();
  // Merely opening or cancelling confirmation must not remove data.
  await panel.getByRole('button', { name: 'Peruuta', exact: true }).click();
  expect(
    (await (await request.get(`${owner}/api/storage?days=1`)).json())
      .detail_rows,
  ).toBe(before.detail_rows);
  await panel
    .getByRole('button', { name: 'Vapauta tilaa', exact: true })
    .click();
  await page.screenshot({
    path: '.local/storage-cleanup-mobile.png',
    fullPage: true,
  });
  await panel
    .getByRole('button', { name: 'Vahvista siivous', exact: true })
    .click();
  await expect(panel.getByRole('status')).toContainText('Siivous on valmis');
  const after = await (await request.get(`${owner}/api/storage?days=1`)).json();
  expect(after.detail_rows).toBe(before.detail_rows - 1);
  expect(after.hourly_rows).toBe(before.hourly_rows);
  expect(after.daily_rows).toBe(before.daily_rows);
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth,
    ),
  ).toBe(true);
  await request.patch(`${owner}/api/family`, {
    headers: { Origin: owner, 'X-Cabin-Request': '1' },
    data: { enabled: true },
  });
  const history = await (
    await request.get(
      `${family}/api/history?sensor=${sensor.id}&from=${at - 3600}&to=${at + 3600}`,
    )
  ).json();
  expect(history.resolution).toBe('hour');
  expect(history.points).toHaveLength(1);
  expect(history.points[0].temperature_min).toBe(record.temperature.min);
  expect(history.points[0].humidity_max).toBe(record.humidity.max);
  await page.goto(family);
  await expect(page.getByRole('checkbox')).toHaveCount(5);
  await expect(
    page.getByRole('region', { name: 'Historia ja tallennustila' }),
  ).toHaveCount(0);
  expect((await request.get(`${family}/api/storage`)).status()).toBe(404);
});

test('owner health, Finnish outage history and explicit update confirmation fit a phone', async ({
  page,
}) => {
  const health = JSON.parse(
    await readFile('packages/contracts/fixtures/health-v1.json', 'utf8'),
  );
  const now = Math.floor(Date.now() / 1000);
  const release = {
    version: '0.4.1-test',
    sha256: 'c'.repeat(64),
    elf_sha256: 'd'.repeat(64),
    size: 8192,
    board: 'waveshare-esp32s3-rlcd-4.2',
  };
  const status = {
    server_time: now,
    settings: { bridge_minutes: 15, sensor_minutes: 20 },
    gateways: [
      {
        id: 'gateway-demo',
        health_at: now,
        operations_checked_at: now,
        health,
      },
    ],
    active: [],
    events: [
      {
        id: 1,
        subject: 'bridge:gateway-demo:offline',
        active: 0,
        created_at: now - 60,
        message: 'Sillan yhteys palautui.',
      },
    ],
    updates: [],
    day: [
      {
        gateway_id: 'gateway-demo',
        samples: 20,
        boots: 1,
        minimum_heap: 16000,
        maximum_queue: 2,
        first_at: now - 6000,
        last_at: now,
      },
    ],
    releases: [release],
  };
  let commands = 0;
  await page.route('**/api/operations', (route) =>
    route.fulfill({ json: status }),
  );
  await page.route('**/api/gateways/gateway-demo/update', async (route) => {
    expect(route.request().method()).toBe('POST');
    expect(route.request().postDataJSON()).toEqual({
      sha256: release.sha256,
      confirm: true,
    });
    commands++;
    await route.fulfill({ json: { status: 'queued' } });
  });
  await page.goto('http://127.0.0.1:8789/');
  await expect(
    page.getByRole('heading', { name: 'Laitteen tila ja ilmoitukset' }),
  ).toBeVisible();
  await page.locator('summary').filter({ hasText: 'Silta 1 · 0.4.0' }).click();
  await expect(
    page.getByText('Vapaa sisäinen muisti', { exact: true }),
  ).toBeVisible();
  await page.getByLabel('Julkaistu versio').selectOption(release.sha256);
  await page
    .getByRole('button', { name: 'Päivitä ohjelmisto', exact: true })
    .click();
  expect(commands).toBe(0);
  await expect(
    page.getByRole('button', { name: 'Vahvista päivitys' }),
  ).toBeVisible();
  await page.getByRole('button', { name: 'Vahvista päivitys' }).click();
  await expect.poll(() => commands).toBe(1);
  await page
    .locator('summary')
    .filter({ hasText: 'Häiriö- ja palautumishistoria' })
    .click();
  await expect(
    page.getByText('Sillan yhteys palautui.', { exact: true }),
  ).toBeVisible();
  await page.setViewportSize({ width: 390, height: 844 });
  expect(
    await page.evaluate(
      () => document.documentElement.scrollWidth <= innerWidth,
    ),
  ).toBe(true);
  await page.screenshot({
    path: '.local/operations-mobile.png',
    fullPage: true,
  });
});
