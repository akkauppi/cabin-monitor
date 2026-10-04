<script lang="ts">
  import { UiError } from './format';
  import { onMount } from 'svelte';
  import type { GatewayConfiguration } from '../../../packages/contracts/index';
  import type { DiscoveryCandidate } from '../../../packages/contracts/discovery';
  import NearbyTags from './NearbyTags.svelte';
  type Sensor = GatewayConfiguration['sensors'][number];
  type Draft = Omit<
    Sensor,
    'low_temperature_c' | 'high_temperature_c' | 'high_humidity_pct'
  > & {
    low_temperature_c: number | null | undefined;
    high_temperature_c: number | null | undefined;
    high_humidity_pct: number | null | undefined;
  };
  let { gatewayId, onSaved }: { gatewayId: string; onSaved: () => void } =
    $props();
  let version = $state(0);
  let interval = $state(300);
  let sensors = $state<Draft[]>([]);
  let busy = $state(false);
  let error = $state('');
  let message = $state('');
  let conflict = $state(false);
  function accept(config: GatewayConfiguration) {
    version = config.version;
    interval = config.measurement_interval_seconds;
    sensors = config.sensors.map((s) => ({ ...s }));
  }
  const endpoint = () =>
    `/api/gateways/${encodeURIComponent(gatewayId)}/configuration`;
  async function load() {
    busy = true;
    error = '';
    message = '';
    try {
      const response = await fetch(endpoint(), {
        credentials: 'same-origin',
        cache: 'no-store',
        signal: AbortSignal.timeout(15_000),
      });
      if (!response.ok)
        throw new UiError(
          'Asetuksia ei voitu ladata. Tarkista omistajan käyttöoikeutesi.',
        );
      accept(await response.json());
      conflict = false;
    } catch (e) {
      error = e instanceof UiError ? e.message : 'Asetuksia ei voitu ladata.';
    } finally {
      busy = false;
    }
  }
  async function save(event: SubmitEvent) {
    event.preventDefault();
    busy = true;
    error = '';
    message = '';
    conflict = false;
    try {
      const response = await fetch(endpoint(), {
        method: 'PATCH',
        credentials: 'same-origin',
        cache: 'no-store',
        signal: AbortSignal.timeout(15_000),
        headers: { 'Content-Type': 'application/json', 'X-Cabin-Request': '1' },
        body: JSON.stringify({
          expected_version: version,
          measurement_interval_seconds: Number(interval),
          upload_interval_seconds: Number(interval),
          sensors: sensors.map((s) => ({
            ...s,
            sensor_id: s.sensor_id.trim().toUpperCase(),
            name: s.name.trim(),
            low_temperature_c: s.low_temperature_c ?? null,
            high_temperature_c: s.high_temperature_c ?? null,
            high_humidity_pct: s.high_humidity_pct ?? null,
          })),
        }),
      });
      const result = await response.json();
      if (!response.ok) {
        conflict = result.error === 'configuration_version_conflict';
        throw new UiError(
          conflict
            ? 'Asetuksia on muutettu muualla. Muokkauksesi ovat yhä näkyvissä. Lataa uusimmat asetukset ennen tallennusta.'
            : result.error === 'sensor_assignment_conflict'
              ? 'Anturi kuuluu toiselle laitteelle tai mökillä on jo viisi anturia. Aiemmat asetukset säilytettiin.'
              : result.error === 'invalid_configuration'
                ? 'Tarkista anturien nimet, järjestys ja varoitusrajat. Alarajan on oltava ylärajaa pienempi.'
                : 'Asetuksia ei tallennettu. Tarkista yhteys ja omistajan käyttöoikeus.',
        );
      }
      accept(result);
      message =
        'Tallennettu palveluun. Laite ottaa asetukset käyttöön seuraavan yhteyden aikana, yleensä puolen minuutin kuluessa.';
      onSaved();
    } catch (e) {
      error = e instanceof UiError ? e.message : 'Asetuksia ei tallennettu.';
    } finally {
      busy = false;
    }
  }
  function addSensor(tag: DiscoveryCandidate) {
    if (
      sensors.length >= 5 ||
      sensors.some((sensor) => sensor.sensor_id === tag.sensor_id)
    )
      return;
    sensors = [
      ...sensors,
      {
        sensor_id: tag.sensor_id,
        name: '',
        display_order: sensors.length,
        low_temperature_c: null,
        high_temperature_c: null,
        high_humidity_pct: null,
      },
    ];
    message = '';
  }
  onMount(() => {
    void load();
  });
</script>

<section class="configuration-editor" aria-labelledby="configuration-title">
  <h3 id="configuration-title">Asetukset: {gatewayId}</h3>
  <p>Lisää vain omat RuuviTagisi. Mökillä voi olla yhteensä viisi anturia.</p>
  {#if error}<p class="notice" role="alert">{error}</p>{/if}
  {#if message}<p class="configuration-success" role="status">{message}</p>{/if}
  {#if conflict}<button type="button" onclick={load} disabled={busy}
      >Lataa uusimmat asetukset</button
    >{/if}
  {#if version > 0}
    <form onsubmit={save}>
      <details class="advanced-settings">
        <summary>Mittausväli</summary>
        <fieldset disabled={busy}>
          <legend>Verkon mittausväli</legend>
          <label
            >Lähetys- ja historiaväli
            <select bind:value={interval}>
              <option value={300}>5 minuutin välein · oletus</option>
              <option value={60}>Minuutin välein</option>
            </select>
          </label>
          <p class="field-help">
            Viiden minuutin väli säästää tiedonsiirtoa. Laitteen oma näyttö ja
            paikalliset varoitukset päivittyvät tästä riippumatta.
          </p>
        </fieldset>
      </details>
      <fieldset disabled={busy}>
        <legend>Valitut anturit ({sensors.length}/5)</legend>
        <NearbyTags
          {gatewayId}
          selectedIds={sensors.map((sensor) => sensor.sensor_id)}
          disabled={busy || sensors.length >= 5}
          onChoose={addSensor}
        />
        <p class="field-help">
          Anna anturille nimi, esimerkiksi Sisällä tai Ulkona (enintään 24
          merkkiä).
        </p>
        {#each sensors as sensor, i (i)}
          <div class="configuration-sensor">
            <h4>{sensor.name || `Nimeä uusi anturi ${i + 1}`}</h4>
            <div class="configuration-fields">
              <label
                >Nimi {i + 1}<input
                  bind:value={sensor.name}
                  required
                  maxlength="24"
                  pattern="[ -~ÄÖÅäöå]+"
                  autocomplete="off"
                  placeholder="Esim. Sisällä tai Ulkona"
                /></label
              >
              <details class="sensor-options">
                <summary>Varoitukset ja järjestys</summary>
                <div class="configuration-fields">
                  <label
                    >Järjestys {i + 1}<input
                      type="number"
                      bind:value={sensor.display_order}
                      required
                      min="0"
                      max="99"
                      step="1"
                    /></label
                  >
                  <label
                    >Lämpötilan alaraja {i + 1} (°C)<input
                      type="number"
                      bind:value={sensor.low_temperature_c}
                      min="-80"
                      max="100"
                      step="0.1"
                      placeholder="Ei käytössä"
                    /></label
                  >
                  <label
                    >Lämpötilan yläraja {i + 1} (°C)<input
                      type="number"
                      bind:value={sensor.high_temperature_c}
                      min="-80"
                      max="100"
                      step="0.1"
                      placeholder="Ei käytössä"
                    /></label
                  >
                  <label
                    >Kosteuden yläraja {i + 1} (%)<input
                      type="number"
                      bind:value={sensor.high_humidity_pct}
                      min="0"
                      max="100"
                      step="0.1"
                      placeholder="Ei käytössä"
                    /></label
                  >
                </div>
              </details>
            </div>
            <button
              type="button"
              class="remove-sensor"
              onclick={() => {
                sensors = sensors.filter((_, index) => index !== i);
                message = '';
              }}>Poista anturi {i + 1} tältä laitteelta</button
            >
          </div>
        {/each}
        {#if sensors.length === 0}<p>
            Etsi anturit yllä olevalla painikkeella, valitse omasi ja nimeä ne.
          </p>{/if}
      </fieldset>
      <p class="field-help">
        Varoitusrajat näkyvät laitteen näytöllä. Ne eivät lähetä ilmoituksia.
        Anturin poistaminen säilyttää aiemman historian.
      </p>
      <div class="configuration-actions">
        <button type="submit" disabled={busy || conflict}
          >{busy ? 'Tallennetaan…' : 'Tallenna asetukset'}</button
        ><span>Asetusversio {version}</span>
      </div>
    </form>
  {:else if busy}<p role="status">Ladataan asetuksia…</p>{/if}
</section>
