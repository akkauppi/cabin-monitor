<script lang="ts">
  import { UiError } from './format';
  import { onMount } from 'svelte';
  import type { Observation } from '../../../packages/contracts/index';
  import History from './History.svelte';
  import InstallApp from './InstallApp.svelte';
  import FamilySettings from './FamilySettings.svelte';
  import StorageSettings from './StorageSettings.svelte';
  import Operations from './Operations.svelte';
  import { value, clockQuality, dateTime } from './format';
  import { freshness } from './freshness';
  import GatewayConfiguration from './GatewayConfiguration.svelte';
  type Current = {
    server_time: number;
    site: { id: string; name: string; timezone: string };
    gateways: {
      id: string;
      last_contact_at: number | null;
      firmware_version: string | null;
      boot_id: string | null;
      uptime_ms: number | null;
      queue_depth: number | null;
      oldest_queued_at: number | null;
      interval_seconds: 60 | 300;
      config_version: number;
    }[];
    sensors: {
      id: number;
      external_id: string;
      name: string;
      display_order: number;
      interval_seconds: 60 | 300;
      latest: Observation | null;
      received_at: number | null;
    }[];
  };
  let data = $state<Current | null>(null);
  let now = $state(Date.now());
  let serverOffset = $state(0);
  let loadedAt = $state<number | null>(null);
  let error = $state('');
  let loading = $state(true);
  let selected = $state<string | null>(null);
  let shared = $state(false);
  let role = $state<'viewer' | 'admin' | null>(null);
  let editingGateway = $state<string | null>(null);
  let inFlight = false;
  let controller: AbortController | undefined;
  const seconds = () => Math.floor((now + serverOffset) / 1000);
  function age(at: number | null | undefined) {
    if (at == null) return 'tuntematon';
    const elapsed = seconds() - at;
    if (elapsed < -5) return `${Math.abs(elapsed)} s edellä · tarkista kello`;
    if (elapsed < 0) return 'juuri nyt';
    if (elapsed < 60) return `${elapsed} s sitten`;
    if (elapsed < 3600) return `${Math.floor(elapsed / 60)} min sitten`;
    if (elapsed < 86400) return `${Math.floor(elapsed / 3600)} h sitten`;
    return `${Math.floor(elapsed / 86400)} vrk sitten`;
  }
  const val = (n: number | null | undefined, digits = 1) => value(n, digits);
  function localTime(at: number | null | undefined) {
    if (at == null) return 'Aika tuntematon';
    return dateTime(at, data?.site.timezone ?? 'Europe/Helsinki', true);
  }
  async function refresh() {
    if (inFlight || document.hidden) return;
    inFlight = true;
    controller = new AbortController();
    const timeout = setTimeout(() => controller?.abort(), 15_000);
    try {
      const result = await fetch('/api/current', {
        credentials: 'same-origin',
        cache: 'no-store',
        signal: controller.signal,
      });
      if (!result.ok)
        throw new UiError(
          result.status === 401 || result.status === 403
            ? 'Ei käyttöoikeutta. Kirjaudu omistajan kutsumalla sähköpostiosoitteella.'
            : 'Mittauspalvelu ei ole juuri nyt käytettävissä.',
        );
      data = (await result.json()) as Current;
      now = Date.now();
      serverOffset = data.server_time * 1000 - now;
      loadedAt = data.server_time * 1000;
      error = '';
    } catch (e) {
      error =
        e instanceof UiError ? e.message : 'Mittauksia ei voitu päivittää.';
    } finally {
      clearTimeout(timeout);
      loading = false;
      inFlight = false;
    }
  }
  onMount(() => {
    void fetch('/api/me', {
      credentials: 'same-origin',
      cache: 'no-store',
      signal: AbortSignal.timeout(15_000),
    })
      .then(async (response) => {
        if (response.ok) {
          const identity = await response.json();
          role = identity.role;
          shared = identity.shared === true;
        }
      })
      .catch(() => {});
    void refresh();
    const poll = setInterval(() => {
      void refresh();
    }, 60_000);
    const clock = setInterval(() => {
      now = Date.now();
    }, 1000);
    const visible = () => {
      if (!document.hidden) void refresh();
    };
    document.addEventListener('visibilitychange', visible);
    return () => {
      clearInterval(poll);
      clearInterval(clock);
      controller?.abort();
      document.removeEventListener('visibilitychange', visible);
    };
  });
</script>

{#snippet readingHelp()}
  <p>
    Näkymä päivittyy minuutin välein. Anturin aika kertoo, milloin arvo
    mitattiin. Viiden minuutin lähetysvälillä mittaus odottaa päivitystä yli
    seitsemän minuutin kohdalla ja on vanhentunut yli yhdentoista minuutin
    kohdalla. Viiva tarkoittaa puuttuvaa arvoa.
  </p>
  <p>
    Ajat näytetään mökin aikavyöhykkeellä ({data?.site.timezone ??
      'Europe/Helsinki'}). Erillisiä ilmoitusviestejä ei lähetetä.
  </p>
{/snippet}

<svelte:head
  ><title>{data?.site.name ?? 'Mökki'} · Mökkimittari</title><meta
    name="description"
    content="Mökin lämpötilat, kosteus ja mittaushistoria."
  /></svelte:head
>

<div class="shell" class:family-view={shared}>
  <header class="masthead">
    <a href="/" class="brand" aria-label="Mökkimittarin etusivu"
      ><img class="brand-mark" src="/icons/app.svg" alt="" /> MÖKKIMITTARI</a
    >
    {#if shared}
      <div class="masthead-actions">
        <button
          class="refresh"
          onclick={refresh}
          disabled={loading}
          aria-label="Päivitä mittaukset"
          title="Päivitä mittaukset">↻</button
        >
        <details class="view-menu">
          <summary>Valikko</summary>
          <div class="view-menu-content">
            <InstallApp />
            <h2>Tietoa mittauksista</h2>
            {@render readingHelp()}
          </div>
        </details>
      </div>
    {:else}<InstallApp />{/if}
  </header>
  <main>
    {#if shared}<h1 class="visually-hidden">Mökin olosuhteet</h1>
    {:else}
      <div class="heading">
        <div>
          <h1>{data?.site.name ?? 'Mökin olosuhteet'}</h1>
        </div>
        <button class="refresh" onclick={refresh} disabled={loading}
          >Päivitä mittaukset <span aria-hidden="true">↻</span></button
        >
      </div>
    {/if}
    {#if error}<div class="notice" role="alert">
        <strong
          >{loadedAt
            ? 'Tallennettu näkymä · päivitys ei onnistu'
            : 'Mittauksia ei saatavilla'}</strong
        >
        <p>{error}</p>
        {#if loadedAt}<p>
            Viimeisin onnistunut päivitys: {age(Math.floor(loadedAt / 1000))}.
            Alla olevat arvot voivat olla vanhentuneita.
          </p>{/if}
      </div>{/if}
    {#if loading}<p role="status" class="empty">Ladataan mökin tietoja…</p>
    {:else if data}
      <div class="section-label" class:visually-hidden={shared}>
        <h2>Mittaukset</h2>
        <span
          >Päivitetty {loadedAt ? age(Math.floor(loadedAt / 1000)) : 'ei vielä'} ·
          päivittyy minuutin välein</span
        >
      </div>
      {#if data.sensors.length === 0}<div class="empty">
          <h3>Antureita ei ole vielä lisätty</h3>
          <p>Omistaja voi etsiä ja nimetä anturit laitteen asetuksista.</p>
        </div>{/if}
      <div class="sensor-grid">
        {#each data.sensors as sensor (sensor.external_id)}
          {@const state = freshness(
            sensor.latest,
            seconds(),
            sensor.interval_seconds,
          )}
          <article class:stale={state !== 'Tuore'} class="sensor-card">
            <div class="card-top">
              <h3>{sensor.name}</h3>
              {#if !shared || state !== 'Tuore'}<span
                  class="badge"
                  class:good={state === 'Tuore'}
                  >{state === 'Tuore' ? '●' : '◷'} {state}</span
                >{/if}
            </div>
            <div class="readings">
              <div>
                <span class="value"
                  >{val(sensor.latest?.latest.temperature_c)}</span
                ><span class="unit">°C</span><span
                  class="measurement-label"
                  class:visually-hidden={shared}>Lämpötila</span
                >
              </div>
              <div class="humidity">
                <span class="value small"
                  >{val(sensor.latest?.latest.humidity_pct)}</span
                ><span class="unit">%</span><span
                  class="measurement-label"
                  class:visually-hidden={shared}>Kosteus</span
                >
              </div>
            </div>
            {#if !shared}<p class="sample-age">
                Mitattu {age(sensor.latest?.last_measurement_at)}
              </p>{/if}
            {#if !shared && sensor.latest?.quality_flags}<p class="quality">
                ⚑ Laatuhuomiot: {sensor.latest.quality_flags} · katso mittauksen lisätiedot
              </p>{/if}
            <button
              class="detail-toggle"
              aria-label={shared
                ? `Mittauksen lisätiedot: ${sensor.name}, mitattu ${age(sensor.latest?.last_measurement_at)}`
                : undefined}
              aria-expanded={selected === sensor.external_id}
              onclick={() =>
                (selected =
                  selected === sensor.external_id ? null : sensor.external_id)}
              >{shared
                ? age(sensor.latest?.last_measurement_at)
                : 'Mittauksen lisätiedot'}
              <span aria-hidden="true"
                >{selected === sensor.external_id ? '−' : '+'}</span
              ></button
            >
            {#if selected === sensor.external_id}<dl class="details">
                {#if !shared}<dt>Anturin tunniste</dt>
                  <dd>{sensor.external_id}</dd>{/if}
                <dt>Mittausaika</dt>
                <dd>{localTime(sensor.latest?.last_measurement_at)}</dd>
                <dt>Kellon tila</dt>
                <dd>
                  {clockQuality[sensor.latest?.clock_quality ?? 'unknown']}
                </dd>
                <dt>Viestin vastaanotto</dt>
                <dd>{age(sensor.latest?.last_packet_at)}</dd>
                <dt>Saapunut palveluun</dt>
                <dd>{localTime(sensor.received_at)}</dd>
                <dt>Lähetysväli</dt>
                <dd>{sensor.interval_seconds / 60} min</dd>
                <dt>Verkkonäkymän vanhentumisraja</dt>
                <dd>
                  {Math.max(300, 2 * sensor.interval_seconds + 60) / 60} min mittauksesta
                </dd>
                <dt>Paristo</dt>
                <dd>{val(sensor.latest?.latest.battery_mv, 0)} mV</dd>
                <dt>Signaali</dt>
                <dd>{val(sensor.latest?.latest.rssi_dbm, 0)} dBm</dd>
                <dt>Ilmanpaine</dt>
                <dd>{val(sensor.latest?.latest.pressure_pa, 0)} Pa</dd>
                <dt>Näytteitä mittausjaksolla</dt>
                <dd>{sensor.latest?.measurement_count ?? 0}</dd>
                {#if shared && sensor.latest?.quality_flags}<dt>
                    Laatuhuomiot
                  </dt>
                  <dd>{sensor.latest.quality_flags}</dd>{/if}
              </dl>{/if}
          </article>
        {/each}
      </div>
      {#if data.sensors.length}<History
          compact={shared}
          sensors={data.sensors}
          timezone={data.site.timezone}
          serverTime={data.server_time}
          updateKey={data.sensors
            .map(
              (s) =>
                `${s.id}:${s.received_at}:${s.latest?.last_measurement_at}`,
            )
            .join(',')}
        />{/if}
      {#if !shared}<section
          class="gateway-section"
          aria-labelledby="gateway-heading"
        >
          <div class="section-label">
            <h2 id="gateway-heading">Laitteen tila</h2>
            <span>Yhteys mittauspalveluun</span>
          </div>
          {#each data.gateways as gateway}
            {@const online =
              gateway.last_contact_at != null &&
              seconds() - gateway.last_contact_at <= 600}
            <div class="gateway">
              <span class="gateway-icon" aria-hidden="true">⌁</span>
              <div class="gateway-name">
                <h3>{gateway.id}</h3>
                <p>
                  {online ? 'Yhteydessä' : 'Ei yhteyttä'} · viimeisin yhteys {age(
                    gateway.last_contact_at,
                  )}
                </p>
                <p>
                  Mittausväli: {gateway.interval_seconds === 60
                    ? '1 minuutti'
                    : '5 minuuttia'}
                </p>
              </div>
              <div class="queue">
                <strong>{gateway.queue_depth ?? '—'}</strong><span
                  >lähettämättä</span
                >
              </div>
              <span class="badge" class:good={online}
                >{online ? '● Yhteydessä' : '◷ Ei yhteyttä'}</span
              >
              {#if role === 'admin'}<button
                  class="configure-bridge"
                  aria-expanded={editingGateway === gateway.id}
                  onclick={() =>
                    (editingGateway =
                      editingGateway === gateway.id ? null : gateway.id)}
                  >Asetukset: {gateway.id}</button
                >{/if}
            </div>
          {/each}
        </section>
      {/if}
      {#if role === 'admin'}<Operations /><FamilySettings /><StorageSettings
        />{/if}
      {#if role === 'admin' && editingGateway}{#key editingGateway}<GatewayConfiguration
            gatewayId={editingGateway}
            onSaved={() => {
              void refresh();
            }}
          />{/key}{/if}
      {#if !shared}<details class="explanation">
          <summary>Mittausten tuoreus ja tulkinta</summary>
          {@render readingHelp()}
        </details>{/if}
    {/if}
  </main>
  {#if !shared}<footer>
      <span>Mökin olosuhdeseuranta</span><span
        >{data?.site.timezone ?? 'Europe/Helsinki'}</span
      >
    </footer>{/if}
</div>
