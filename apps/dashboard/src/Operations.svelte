<script lang="ts">
  import { onMount } from 'svelte';
  import type {
    GatewayHealth,
    FirmwareRelease,
  } from '../../../packages/contracts/operations';
  type Event = {
    id: number;
    subject: string;
    active: number;
    created_at: number;
    message: string;
  };
  type Status = {
    server_time: number;
    settings: { bridge_minutes: number; sensor_minutes: number };
    gateways: {
      id: string;
      health_at: number | null;
      operations_checked_at: number | null;
      health: GatewayHealth | null;
    }[];
    active: { subject: string; changed_at: number; message: string }[];
    events: Event[];
    releases: FirmwareRelease[];
    updates: {
      gateway_id: string;
      version: string;
      status: string;
      detail: string;
      updated_at: number;
    }[];
    day: {
      gateway_id: string;
      samples: number;
      boots: number;
      minimum_heap: number;
      maximum_queue: number;
      first_at: number;
      last_at: number;
    }[];
  };
  let data = $state<Status | null>(null),
    error = $state(''),
    message = $state(''),
    busy = $state(false);
  let bridgeMinutes = $state(15),
    sensorMinutes = $state(20),
    chosen = $state<Record<string, string>>({}),
    confirming = $state('');
  let loading = false;
  const statusNames: Record<string, string> = {
    queued: 'Odottaa siltaa',
    downloading: 'Ladataan laitteeseen',
    booting: 'Käynnistys ja toimintatesti',
    confirmed: 'Päivitys vahvistettu',
    failed: 'Päivitys epäonnistui',
    cancelled: 'Peruttu',
    expired: 'Pyyntö vanheni',
  };
  const reasons: Record<string, string> = {
    rolled_back: 'Laite palasi aiempaan versioon.',
    startup_check_failed: 'Uusi versio ei läpäissyt toimintatestiä.',
    interrupted: 'Lataus keskeytyi. Aiempaa versiota ei vaihdettu.',
  };
  const time = (at: number) =>
    new Intl.DateTimeFormat('fi-FI', {
      timeZone: 'Europe/Helsinki',
      dateStyle: 'short',
      timeStyle: 'short',
    }).format(at * 1000);
  const kb = (n: number) => `${Math.round(n / 1024)} kt`;
  const duration = (ms: number) =>
    `${Math.floor(ms / 86400000)} vrk ${Math.floor(ms / 3600000) % 24} h ${Math.floor(ms / 60000) % 60} min`;
  async function api(path: string, method = 'GET', body?: unknown) {
    const r = await fetch(path, {
      method,
      credentials: 'same-origin',
      cache: 'no-store',
      signal: AbortSignal.timeout(20000),
      headers:
        method === 'GET'
          ? {}
          : { 'Content-Type': 'application/json', 'X-Cabin-Request': '1' },
      ...(body === undefined ? {} : { body: JSON.stringify(body) }),
    });
    if (!r.ok) throw new Error();
    return await r.json();
  }
  async function load(initial = false) {
    if (loading) return;
    loading = true;
    try {
      data = await api('/api/operations');
      if (initial && data) {
        bridgeMinutes = data.settings.bridge_minutes;
        sensorMinutes = data.settings.sensor_minutes;
      }
      error = '';
    } catch {
      error =
        'Laitteen tilaa ei voitu päivittää. Näytetyt tiedot voivat olla vanhoja.';
    } finally {
      loading = false;
    }
  }
  async function save() {
    busy = true;
    message = '';
    try {
      data = await api('/api/operations', 'PATCH', {
        bridge_minutes: bridgeMinutes,
        sensor_minutes: sensorMinutes,
      });
      message = 'Ilmoitusrajat tallennettu.';
      error = '';
    } catch {
      error = 'Ilmoitusrajoja ei voitu tallentaa.';
    } finally {
      busy = false;
    }
  }
  async function update(gateway: string, cancel = false) {
    busy = true;
    message = '';
    confirming = '';
    try {
      await api(
        `/api/gateways/${gateway}/update`,
        cancel ? 'DELETE' : 'POST',
        cancel ? undefined : { sha256: chosen[gateway], confirm: true },
      );
      message = cancel
        ? 'Päivityspyyntö peruttu.'
        : 'Päivityspyyntö tallennettu. Silta noutaa sen seuraavalla yhteydenotolla.';
      await load();
    } catch {
      error =
        'Päivityspyyntö ei onnistunut. Päivitä tilanne: silta voi olla poissa verkosta tai päivitys jo käynnissä.';
    } finally {
      busy = false;
    }
  }
  onMount(() => {
    void load(true);
    const timer = setInterval(() => {
      if (!document.hidden && !busy) void load();
    }, 60000);
    return () => clearInterval(timer);
  });
</script>

<section class="operations" aria-labelledby="operations-heading">
  <div class="section-label">
    <h2 id="operations-heading">Laitteen tila ja ilmoitukset</h2>
    <button disabled={busy} onclick={() => load()}>Päivitä tila</button>
  </div>
  {#if error}<p role="alert" class="notice">{error}</p>{/if}
  {#if message}<p role="status">{message}</p>{/if}
  {#if data}
    <p class="muted">
      Ilmoitukset näkyvät tällä sivulla. Tarkistus viiden minuutin välein;
      erillisiä viestejä ei lähetetä.
    </p>
    {#each data.active as event (event.subject)}<p class="notice">
        <strong>{event.message}</strong> <span>{time(event.changed_at)}</span>
      </p>{/each}
    {#if !data.active.length}<p>Ei avoimia häiriöilmoituksia.</p>{/if}
    {#each data.gateways as gateway, index (gateway.id)}
      {@const h = gateway.health}
      {@const stale =
        !gateway.health_at || data.server_time - gateway.health_at > 180}
      {@const day = data.day.find((d) => d.gateway_id === gateway.id)}
      {@const u = data.updates.find((u) => u.gateway_id === gateway.id)}
      {@const updating =
        u && ['queued', 'downloading', 'booting'].includes(u.status)}
      <details class="device">
        <summary
          >Silta {index + 1} · {h
            ? h.firmware_version
            : 'Odottaa uutta ohjelmistoa'} · {stale
            ? 'tilatieto ei ole tuore'
            : 'tilatieto ajan tasalla'}</summary
        >
        {#if h}
          <p class="muted">
            Tilatieto {time(gateway.health_at!)}. Käynnissä {duration(
              h.uptime_ms,
            )}.
          </p>
          <dl>
            <div>
              <dt>Antureiden kuuntelu</dt>
              <dd>{h.ble_scanning ? 'Toiminnassa' : 'Ei toimi'}</dd>
            </div>
            <div>
              <dt>Paikallinen tallennus</dt>
              <dd>{h.storage_ready ? 'Toiminnassa' : 'Häiriö'}</dd>
            </div>
            <div>
              <dt>Näyttö</dt>
              <dd>{h.display_ready ? 'Toiminnassa' : 'Häiriö'}</dd>
            </div>
            <div>
              <dt>Kello</dt>
              <dd>
                {h.clock_quality === 'synchronized'
                  ? 'Verkosta synkronoitu'
                  : h.clock_quality === 'rtc'
                    ? 'Laitteen kello'
                    : h.clock_quality === 'reconstructed'
                      ? 'Palautettu'
                      : 'Aika puuttuu'}
              </dd>
            </div>
            <div>
              <dt>Lähetysjono</dt>
              <dd>{h.queue_depth} / {h.queue_capacity}</dd>
            </div>
            <div>
              <dt>Menetetyt / hylätyt jaksot</dt>
              <dd>{h.data_loss_count} / {h.quarantined_records}</dd>
            </div>
            <div>
              <dt>Vapaa sisäinen muisti</dt>
              <dd>{kb(h.free_internal_heap_bytes)}</dd>
            </div>
            <div>
              <dt>Muistia vähimmillään</dt>
              <dd>{kb(h.minimum_free_internal_heap_bytes)}</dd>
            </div>
          </dl>
          {#if day}<p>
              Viimeiset 24 h: {day.samples} tilanäytettä, {day.boots} havaittua käynnistyskertaa,
              jono enintään {day.maximum_queue} jaksoa, muistia vähimmillään {kb(
                day.minimum_heap,
              )}.
            </p>{/if}
          <div class="updates">
            <h3>Ohjelmistopäivitys</h3>
            <p>
              Omistajan käynnistämä päivitys tarkistetaan allekirjoituksella.
              Toimintatestin epäonnistuessa laite palaa edelliseen versioon.
            </p>
            {#if u}<p role="status">
                <strong
                  >{u.version} · {statusNames[u.status] ?? u.status}</strong
                >
                · {time(u.updated_at)}
                {u.detail
                  ? (reasons[u.detail] ??
                    'Tarkistus epäonnistui; aiempi ohjelmisto säilyy.')
                  : ''}
              </p>{/if}
            {#if u?.status === 'queued'}<button
                disabled={busy}
                onclick={() => update(gateway.id, true)}
                >Peru odottava päivitys</button
              >{/if}
            {#if !updating}
              <label
                >Julkaistu versio<select
                  bind:value={chosen[gateway.id]}
                  disabled={busy || stale}
                  ><option value="">Valitse versio</option
                  >{#each data.releases.filter((r) => r.elf_sha256 !== h.elf_sha256) as release}<option
                      value={release.sha256}>{release.version}</option
                    >{/each}</select
                ></label
              >
              <button
                disabled={busy ||
                  stale ||
                  !chosen[gateway.id] ||
                  !h.storage_ready}
                onclick={() => (confirming = gateway.id)}
                >Päivitä ohjelmisto</button
              >
              {#if confirming === gateway.id}<div class="notice">
                  <p>
                    Silta käynnistyy uudelleen. Mittauksiin voi tulla lyhyt
                    katko. Aloitetaanko valittu päivitys?
                  </p>
                  <button disabled={busy} onclick={() => update(gateway.id)}
                    >Vahvista päivitys</button
                  ><button disabled={busy} onclick={() => (confirming = '')}
                    >Peru</button
                  >
                </div>{/if}
            {/if}
          </div>
        {:else}<p>
            Etätilatiedot ja verkkopäivitykset tulevat käyttöön ensimmäisen
            USB-päivityksen jälkeen.
          </p>{/if}
        <p class="muted">
          Viimeisin ilmoitustarkistus: {gateway.operations_checked_at
            ? time(gateway.operations_checked_at)
            : 'odottaa ensimmäistä tarkistusta'}
        </p>
      </details>
    {/each}
    <details>
      <summary>Ilmoitusrajat</summary>
      <form
        onsubmit={(e) => {
          e.preventDefault();
          void save();
        }}
      >
        <label
          >Silta ei vastaa (min)<input
            type="number"
            min="10"
            max="120"
            required
            bind:value={bridgeMinutes}
          /></label
        >
        <label
          >Anturin mittaukset puuttuvat (min)<input
            type="number"
            min="15"
            max="240"
            required
            bind:value={sensorMinutes}
          /></label
        >
        <button disabled={busy} type="submit">Tallenna ilmoitusrajat</button>
      </form>
      <p>
        Ilmoitus syntyy seuraavassa tarkistuksessa rajan ylittymisen jälkeen.
        Anturihäiriö ilmoitetaan, kun sillan yhteys toimii. Palautuminen
        tallentuu historiaan.
      </p>
    </details>
    <details>
      <summary>Häiriö- ja palautumishistoria ({data.events.length})</summary>
      {#if !data.events.length}<p>Ei vielä tapahtumia.</p>{/if}
      <ol class="events">
        {#each data.events as event (event.id)}<li>
            <time>{time(event.created_at)}</time><span
              class:recovered={!event.active}
              >{event.active ? 'Häiriö' : 'Palautunut'}</span
            ><span>{event.message}</span>
          </li>{/each}
      </ol>
      <p class="muted">
        Viimeisimmät 50 tapahtumaa. Historia säilyy enintään 90 vrk ja 500
        tapahtumaa; laitteen tilanäytteet 30 vrk.
      </p>
    </details>
  {/if}
</section>

<style>
  .operations {
    border-top: 1px solid var(--line, #ccc);
    padding-top: 1.5rem;
    margin-top: 1.5rem;
  }
  details {
    border-top: 1px solid var(--line, #ccc);
    padding: 1rem 0;
  }
  summary {
    cursor: pointer;
    font-weight: 650;
  }
  .muted {
    color: var(--muted, #555);
    font-size: 0.85rem;
  }
  dl {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(180px, 1fr));
    gap: 0.75rem;
  }
  dl div {
    border-left: 2px solid var(--line, #ccc);
    padding-left: 0.75rem;
  }
  dt {
    font-size: 0.8rem;
    color: var(--muted, #555);
  }
  dd {
    margin: 0.25rem 0;
    font-weight: 650;
  }
  form {
    display: flex;
    gap: 0.75rem;
    flex-wrap: wrap;
    align-items: end;
    padding-top: 1rem;
  }
  label {
    display: flex;
    flex-direction: column;
    gap: 0.4rem;
    font-size: 0.85rem;
  }
  input,
  select {
    border: 1px solid #999;
    border-radius: 0;
    padding: 0.55rem;
    background: white;
    color: black;
    max-width: 100%;
  }
  .updates {
    border-top: 1px solid var(--line, #ccc);
    margin-top: 1rem;
    padding-top: 0.5rem;
  }
  .updates label {
    display: inline-flex;
    margin-right: 0.5rem;
  }
  .events {
    list-style: none;
    padding: 0;
  }
  .events li {
    display: flex;
    gap: 0.6rem;
    flex-wrap: wrap;
    padding: 0.6rem 0;
    border-bottom: 1px solid var(--line, #ccc);
    font-size: 0.85rem;
  }
  .events time {
    color: var(--muted, #555);
  }
  .recovered {
    color: var(--accent, #006b60);
  }
  .notice span {
    font-size: 0.8rem;
  }
  .notice button {
    margin-right: 0.5rem;
  }
</style>
