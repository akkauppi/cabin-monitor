<script lang="ts">
  import { onMount } from 'svelte';
  type InstallChoice = { outcome: 'accepted' | 'dismissed' };
  type InstallPrompt = Event & {
    prompt: () => Promise<InstallChoice | void>;
    userChoice?: Promise<InstallChoice>;
  };
  let prompt = $state<InstallPrompt | null>(null);
  let installed = $state(false);
  let help = $state(false);
  let working = $state(false);
  let ios = $state(false);
  onMount(() => {
    const standalone = matchMedia('(display-mode: standalone)');
    const update = () => {
      installed =
        standalone.matches ||
        (navigator as Navigator & { standalone?: boolean }).standalone === true;
    };
    ios =
      /iPad|iPhone|iPod/.test(navigator.userAgent) ||
      (navigator.platform === 'MacIntel' && navigator.maxTouchPoints > 1);
    update();
    const available = (event: Event) => {
      event.preventDefault();
      prompt = event as InstallPrompt;
    };
    const complete = () => {
      installed = true;
      prompt = null;
      help = false;
    };
    window.addEventListener('beforeinstallprompt', available);
    window.addEventListener('appinstalled', complete);
    standalone.addEventListener('change', update);
    return () => {
      window.removeEventListener('beforeinstallprompt', available);
      window.removeEventListener('appinstalled', complete);
      standalone.removeEventListener('change', update);
    };
  });
  async function install() {
    if (!prompt) {
      help = !help;
      return;
    }
    const pending = prompt;
    prompt = null;
    working = true;
    try {
      const result = await pending.prompt();
      const choice = pending.userChoice ? await pending.userChoice : result;
      help = choice?.outcome !== 'accepted';
    } catch {
      help = true;
    } finally {
      working = false;
    }
  }
</script>

{#if !installed}
  <div class="install-app">
    <button
      class="install-button"
      onclick={install}
      disabled={working}
      aria-expanded={help}
      aria-controls="install-help"
    >
      <span aria-hidden="true">＋</span> Lisää aloitusnäyttöön
    </button>
    {#if help}
      <div
        class="install-help"
        id="install-help"
        role="region"
        aria-label="Aloitusnäyttöön lisäämisen ohje"
      >
        <strong>Mökkimittari puhelimeen</strong>
        {#if ios}
          <p>
            Avaa tämä sivu Safarissa. Valitse Jaa → Lisää Koti-valikkoon, ota
            Avaa verkkoappina käyttöön ja vahvista lisäys.
          </p>
        {:else}
          <p>
            Avaa selaimen valikko (⋮) ja valitse Lisää aloitusnäyttöön tai
            Asenna sovellus. Vahvista lisäys selaimessa.
          </p>
          <p>
            Jos valintaa ei näy, avaa tämä sivu Chromessa tai Edgessä.
            Tietokoneella voit käyttää myös osoiterivin asennuskuvaketta.
          </p>
        {/if}
        <p>
          Kuvake avaa tämän saman näkymän. Mittausten lataaminen tarvitsee
          verkkoyhteyden.
        </p>
        <button class="install-button" onclick={() => (help = false)}
          >Sulje ohje</button
        >
      </div>
    {/if}
  </div>
{/if}
