<script lang="ts">
  import { onMount } from 'svelte';
  import { value as numberValue } from './format';
  import {
    discoveryStateSchema,
    type DiscoveryState,
    type DiscoveryCandidate,
  } from '../../../packages/contracts/discovery';
  let {
    gatewayId,
    selectedIds,
    disabled = false,
    onChoose,
  }: {
    gatewayId: string;
    selectedIds: string[];
    disabled?: boolean;
    onChoose: (tag: DiscoveryCandidate) => void;
  } = $props();
  let scan = $state<DiscoveryState>({
    request_id: null,
    status: 'idle',
    expires_at: null,
    reported_at: null,
    candidates: [],
  });
  let labels = $state<string[]>([]);
  let busy = $state(false);
  let error = $state('');
  let now = $state(Date.now());
  let timer: ReturnType<typeof setTimeout> | undefined;
  let controller: AbortController | undefined;
  let disposed = false;
  let generation = 0;
  const active = $derived(
    scan.status === 'waiting' || scan.status === 'scanning',
  );
  const expired = $derived(
    scan.expires_at !== null && now / 1000 >= scan.expires_at,
  );
  const value = (number: number | null) => numberValue(number);
  function age(tag: DiscoveryCandidate) {
    const seconds = Math.max(
      0,
      Math.floor(
        now / 1000 -
          (scan.reported_at ?? now / 1000) +
          tag.last_packet_age_ms / 1000,
      ),
    );
    return seconds < 5
      ? 'Vastaanotettu juuri nyt'
      : seconds < 60
        ? `Vastaanotettu ${seconds} s sitten`
        : `Vastaanotettu ${Math.floor(seconds / 60)} min sitten`;
  }
  async function request(method = 'GET') {
    const current = ++generation;
    clearTimeout(timer);
    controller?.abort();
    const pending = new AbortController();
    controller = pending;
    const timeout = setTimeout(() => pending.abort(), 15_000);
    busy = method !== 'GET';
    error = '';
    try {
      const response = await fetch(
        `/api/gateways/${encodeURIComponent(gatewayId)}/discovery`,
        {
          method,
          credentials: 'same-origin',
          cache: 'no-store',
          signal: controller.signal,
          headers: method === 'GET' ? {} : { 'X-Cabin-Request': '1' },
        },
      );
      if (!response.ok)
        throw new Error('Laitteeseen ei saada yhteyttä. Yritä uudelleen.');
      const result = discoveryStateSchema.parse(await response.json());
      if (disposed || current !== generation) return;
      if (result.request_id !== scan.request_id) labels = [];
      for (const tag of result.candidates)
        if (!labels.includes(tag.sensor_id))
          labels = [...labels, tag.sensor_id];
      scan = result;
      if (result.status === 'waiting' || result.status === 'scanning')
        timer = setTimeout(() => void request(), 2000);
    } catch (failure) {
      if (!disposed && current === generation)
        error =
          failure instanceof Error && failure.name === 'AbortError'
            ? 'Pyyntö aikakatkaistiin. Tarkista laitteen verkkoyhteys ja yritä uudelleen.'
            : 'Anturihakua ei voitu päivittää. Valintasi ovat tallessa.';
    } finally {
      clearTimeout(timeout);
      if (current === generation) busy = false;
    }
  }
  onMount(() => {
    void request();
    const clock = setInterval(() => (now = Date.now()), 1000);
    return () => {
      disposed = true;
      ++generation;
      clearTimeout(timer);
      clearInterval(clock);
      controller?.abort();
    };
  });
</script>

<section class="nearby-tags" aria-labelledby="nearby-tags-title">
  <h4 id="nearby-tags-title">Etsi anturit</h4>
  <p>
    Laite etsii lähellä olevat RuuviTagit. Valitse omasi ja nimeä ne sijainnin
    mukaan.
  </p>
  <div class="discovery-actions">
    <button
      type="button"
      onclick={() => request('POST')}
      disabled={busy || disabled || (active && !expired)}
    >
      {active && !expired
        ? 'Etsitään antureita…'
        : 'Etsi lähellä olevat anturit'}
    </button>
    {#if active && !expired}<button
        type="button"
        onclick={() => request('DELETE')}
        disabled={busy}>Lopeta haku</button
      >{/if}
  </div>
  {#if error}<p class="notice" role="alert">{error}</p>
    <button type="button" onclick={() => request()} disabled={busy}
      >Yritä hakua uudelleen</button
    >
  {/if}
  <p class="field-help" role="status">
    {#if expired}Hakutulokset ovat vanhentuneet. Käynnistä haku uudelleen.
    {:else if scan.status === 'waiting'}Odotetaan laitetta. Pidä se päällä ja
      Wi-Fi-verkossa.
    {:else if scan.status === 'scanning'}Haku kestää minuutin. Mittaukset
      päivittyvät anturien lähettäessä tietoja.
    {:else if scan.status === 'complete' && scan.candidates.length === 0}Antureita
      ei löytynyt. Siirrä anturi lähemmäs laitetta ja hae uudelleen.
    {:else if scan.status === 'complete'}Haku valmis. Valitse seurattavat
      anturit.
    {:else}Anturi lisätään vasta, kun valitset sen ja tallennat asetukset.{/if}
  </p>
  {#if scan.candidates.length > 0 && !expired}
    <p class="field-help">
      Erota samankaltaiset anturit pitämällä yhtä kädessä ja seuraamalla
      lämpötilan nousua haun aikana.
    </p>
    <div class="nearby-grid">
      {#each scan.candidates as tag (tag.sensor_id)}
        {@const number = labels.indexOf(tag.sensor_id) + 1}
        {@const added = selectedIds.includes(tag.sensor_id)}
        <article class="nearby-tag" class:chosen={added}>
          <h5>Lähellä oleva anturi {number}</h5>
          <p class="nearby-reading">
            {value(tag.temperature_c)} °C
            <span>{value(tag.humidity_pct)}% kosteutta</span>
          </p>
          <p class="field-help">
            {age(tag)} · {tag.rssi_dbm >= -65
              ? 'Vahva signaali'
              : tag.rssi_dbm >= -85
                ? 'Hyvä signaali'
                : 'Heikko signaali'}
          </p>
          <button
            type="button"
            onclick={() => onChoose(tag)}
            disabled={added || disabled}
            aria-label={added
              ? `Anturi ${number} lisätty`
              : `Lisää anturi ${number}`}
          >
            {added ? 'Lisätty' : 'Lisää tämä anturi'}
          </button>
        </article>
      {/each}
    </div>
  {/if}
</section>
