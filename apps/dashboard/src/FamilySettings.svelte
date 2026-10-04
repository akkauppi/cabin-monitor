<script lang="ts">
  import { onMount } from 'svelte';
  let enabled = $state(false),
    url = $state<string | null>(null),
    busy = $state(true),
    error = $state(''),
    message = $state('');
  async function request(next?: boolean) {
    busy = true;
    error = '';
    message = '';
    try {
      const response = await fetch('/api/family', {
        method: next === undefined ? 'GET' : 'PATCH',
        credentials: 'same-origin',
        cache: 'no-store',
        signal: AbortSignal.timeout(15000),
        headers:
          next === undefined
            ? {}
            : { 'Content-Type': 'application/json', 'X-Cabin-Request': '1' },
        body:
          next === undefined ? undefined : JSON.stringify({ enabled: next }),
      });
      if (!response.ok) throw new Error();
      const state = await response.json();
      enabled = state.enabled;
      url = state.url;
      if (next !== undefined)
        message = enabled
          ? 'Katselulinkki on käytössä. Voit jakaa sen perheelle.'
          : 'Katselulinkki on poistettu käytöstä.';
    } catch {
      error =
        'Katselulinkin asetusta ei voitu tallentaa tai ladata. Yritä uudelleen.';
    } finally {
      busy = false;
    }
  }
  async function copy() {
    try {
      await navigator.clipboard.writeText(url!);
      message = 'Linkki kopioitu.';
    } catch {
      message = 'Kopioi linkki alla olevasta osoitteesta.';
    }
  }
  onMount(() => {
    void request();
  });
</script>

<section class="family-settings" aria-labelledby="family-heading">
  <h2 id="family-heading">Perheen katselulinkki</h2>
  <p>
    Linkistä näkee nykyiset arvot ja historian ilman kirjautumista. Kaikki
    osoitteen tietävät voivat katsella tietoja. Asetuksia voi muuttaa vain
    omistajan kirjautumisella.
  </p>
  <label class="sharing-switch"
    ><input
      type="checkbox"
      checked={enabled}
      disabled={busy}
      onchange={(event) => request(event.currentTarget.checked)}
    /> Salli katselu ilman kirjautumista</label
  >{#if enabled && url}<div class="share-link">
      <a href={url} target="_blank" rel="noreferrer">{url}</a><button
        onclick={copy}>Kopioi linkki</button
      >
    </div>{/if}{#if message}<p role="status">{message}</p>{/if}{#if error}<p
      role="alert"
      class="notice"
    >
      {error}
    </p>
    <button onclick={() => request()}>Yritä uudelleen</button>{/if}
  <p class="field-help">
    Voit poistaa linkin käytöstä milloin tahansa. Jo nähtyjä arvoja ei voi
    perua. Kirjautumista käyttävän näkymän istunnon enimmäispituus on yksi
    kuukausi.
  </p>
</section>
