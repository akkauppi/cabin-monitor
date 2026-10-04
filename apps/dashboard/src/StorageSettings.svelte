<script lang="ts">
  import { onMount } from 'svelte';
  import type { StorageStatus } from '../../../packages/contracts/storage';
  let storage = $state<StorageStatus | null>(null);
  let days = $state(30);
  let busy = $state(false);
  let error = $state('');
  let message = $state('');
  let confirming = $state(false);
  const count = (n: number) => new Intl.NumberFormat('fi-FI').format(n);
  const mb = (n: number) =>
    new Intl.NumberFormat('fi-FI', { maximumFractionDigits: 1 }).format(
      n / 1_000_000,
    );
  async function load(initial = false) {
    busy = true;
    error = '';
    confirming = false;
    try {
      const response = await fetch(
        `/api/storage${initial ? '' : `?days=${days}`}`,
        {
          credentials: 'same-origin',
          cache: 'no-store',
          signal: AbortSignal.timeout(20000),
        },
      );
      if (!response.ok) throw new Error();
      storage = await response.json();
      if (storage) days = storage.preview_days;
    } catch {
      error = 'Tallennustilan tietoja ei voitu ladata. Yritä uudelleen.';
      storage = null;
    } finally {
      busy = false;
    }
  }
  async function clean() {
    busy = true;
    error = '';
    message = '';
    try {
      const response = await fetch('/api/storage/cleanup', {
        method: 'POST',
        credentials: 'same-origin',
        cache: 'no-store',
        headers: { 'Content-Type': 'application/json', 'X-Cabin-Request': '1' },
        body: JSON.stringify({ detail_days: days, confirm: true }),
        signal: AbortSignal.timeout(25000),
      });
      if (!response.ok) throw new Error();
      const result = await response.json();
      storage = result.status;
      message =
        `Poistettu ${count(result.removed.details)} yksityiskohtaista mittausjaksoa. ` +
        (storage!.removable_details > 0
          ? 'Siivous jatkuu automaattisesti pienissä erissä. Voit sulkea sivun.'
          : 'Siivous on valmis.');
      confirming = false;
    } catch {
      error =
        'Siivouksen tulosta ei voitu vahvistaa. Päivitä tilanne ennen uutta yritystä.';
      confirming = false;
      storage = null;
    } finally {
      busy = false;
    }
  }
  onMount(() => {
    void load(true);
  });
</script>

<section class="storage-settings" aria-labelledby="storage-heading">
  <div class="section-label">
    <h2 id="storage-heading">Historia ja tallennustila</h2>
    <button disabled={busy} onclick={() => load()}>Päivitä tilanne</button>
  </div>
  {#if busy && !storage}<p role="status">
      Ladataan tallennustilan tietoja…
    </p>{/if}
  {#if storage}
    <div class="retention-periods">
      <div>
        <strong>{storage.policy.detail_days} vrk</strong><span
          >Tarkat mittausjaksot</span
        >
      </div>
      <div>
        <strong>5 vuotta</strong><span>Tuntien min / max / keskiarvo</span>
      </div>
      <div>
        <strong>10 vuotta</strong><span>Päivien min / max / keskiarvo</span>
      </div>
    </div>
    <p class="field-help">
      Automaattinen siivous säilyttää pitkän aikavälin lämpötila- ja
      kosteustiedot. Yhden minuutin mittausvälillä tarkkaa historiaa säilytetään
      7 vrk, viiden minuutin välillä 30 vrk. Vanhempia arvoja voi tutkia tunti-
      ja päivätasolla.
    </p>
    <p>
      {#if storage.database_bytes !== null}Tietokanta {mb(
          storage.database_bytes,
        )} / 500 Mt ·
      {/if}{count(storage.detail_rows)} tarkkaa jaksoa · {count(
        storage.hourly_rows,
      )} tuntia · {count(storage.daily_rows)} päivää
    </p>
    <details class="cleanup-controls">
      <summary>Vapauta tallennustilaa</summary>
      <label
        >Säilytä tarkkaa historiaa
        <select
          bind:value={days}
          disabled={busy}
          onchange={(event) => {
            days = Number(event.currentTarget.value);
            message = '';
            void load();
          }}
        >
          <option value={30} disabled={storage.policy.detail_days < 30}
            >30 vuorokautta</option
          ><option value={7}>7 vuorokautta</option><option value={1}
            >1 vuorokausi</option
          >
        </select>
      </label>
      <p>
        Tämä on kertaluonteinen siivous. Automaattinen säilytysaika pysyy
        ennallaan. Tunti- ja päivätiedot sekä anturien viimeisimmät arvot
        säilyvät.
      </p>
      <p class="cleanup-preview">
        Poistettavissa {count(storage.removable_details)} tarkkaa mittausjaksoa ({mb(
          storage.removable_payload_bytes,
        )} Mt mittaussisältöä). Vapautuva tila on arvio. Tietokanta käyttää vapautuneen
        tilan seuraavien mittausten tallentamiseen.
      </p>
      {#if storage.protected_current}<p>
          {count(storage.protected_current)} viimeisintä anturiarvoa suojataan poistamiselta.
        </p>{/if}
      {#if storage.blocked_details}<p role="alert" class="notice">
          {count(storage.blocked_details)} jaksoa säilytetään, koska yhteenvetojen
          tarkistus ei onnistunut. Niitä ei poisteta.
        </p>{/if}
      {#if confirming}
        <div
          class="cleanup-confirm"
          role="group"
          aria-label="Vahvista historian siivous"
        >
          <p>
            Poistetaanko esikatselun mukaiset tarkat jaksot? Poistoa ei voi
            perua tässä näkymässä. Pitkän aikavälin minimit ja maksimit
            säilyvät.
          </p>
          <button disabled={busy} onclick={clean}>Vahvista siivous</button
          ><button disabled={busy} onclick={() => (confirming = false)}
            >Peruuta</button
          >
        </div>
      {:else}<button
          disabled={busy || storage.removable_details === 0}
          onclick={() => (confirming = true)}>Vapauta tilaa</button
        >{/if}
    </details>
  {/if}
  {#if message}<p role="status">{message}</p>{/if}
  {#if error}<p role="alert" class="notice">{error}</p>{/if}
</section>
