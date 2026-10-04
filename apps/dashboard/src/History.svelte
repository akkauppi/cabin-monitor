<script lang="ts">
  import { onMount, untrack } from 'svelte';
  import type {
    History,
    HistoryPoint,
  } from '../../../packages/contracts/history';
  import { value, dateTime } from './format';
  let {
    sensors,
    timezone = 'Europe/Helsinki',
    serverTime,
  }: {
    sensors: { id: number; name: string }[];
    timezone?: string;
    serverTime?: number;
  } = $props();
  let sensorIds = $state<number[]>([]);
  let hours = $state(24);
  let end = $state(Math.floor(Date.now() / 1000));
  let metric = $state<'temperature' | 'humidity'>('temperature');
  let histories = $state<History[]>([]);
  let selected = $state(0);
  let busy = $state(false);
  let failed = $state<number[]>([]);
  let ready = $state(false);
  let controller: AbortController | undefined;
  let generation = 0;
  let chartWidth = $state(640);
  const chartRight = $derived(chartWidth - 28);
  const plotWidth = $derived(chartWidth - 86);
  const currentTime = () => serverTime ?? Math.floor(Date.now() / 1000);
  const unit = $derived(metric === 'temperature' ? '°C' : '%');
  const title = $derived(
    metric === 'temperature' ? 'Lämpötila' : 'Ilmankosteus',
  );
  const source = $derived(histories[0]);
  const from = $derived(source?.from ?? end - hours * 3600);
  const to = $derived(source?.to ?? end);
  const times = $derived(
    [...new Set(histories.flatMap((h) => h.points.map((p) => p.at)))].sort(
      (a, b) => a - b,
    ),
  );
  const chosenAt = $derived(times[Math.min(selected, times.length - 1)]);
  const lowKey = $derived(
    `${metric}_min` as 'temperature_min' | 'humidity_min',
  );
  const highKey = $derived(
    `${metric}_max` as 'temperature_max' | 'humidity_max',
  );
  const series = $derived(
    histories.map((data) => ({
      ...data,
      marker:
        Math.max(
          0,
          sensors.findIndex((s) => s.id === data.sensor.id),
        ) % 5,
      color: `series-${
        Math.max(
          0,
          sensors.findIndex((s) => s.id === data.sensor.id),
        ) % 5
      }`,
      byTime: new Map(data.points.map((p) => [p.at, p])),
      minimum: data.points.reduce<number | null>(
        (low, p) =>
          p[lowKey] === null ? low : Math.min(low ?? Infinity, p[lowKey]!),
        null,
      ),
      maximum: data.points.reduce<number | null>(
        (high, p) =>
          p[highKey] === null ? high : Math.max(high ?? -Infinity, p[highKey]!),
        null,
      ),
    })),
  );
  const chosenUntil = $derived(
    Math.max(
      chosenAt ?? from,
      ...series.map((s) => s.byTime.get(chosenAt)?.until ?? 0),
    ),
  );
  const firstAvailable = $derived(
    histories.reduce<number | null>(
      (first, h) =>
        h.first_available_at === null
          ? first
          : Math.min(first ?? Infinity, h.first_available_at),
      null,
    ),
  );
  const bounds = $derived.by(() => {
    const numbers = histories
      .flatMap((h) => h.points.flatMap((p) => [p[lowKey], p[highKey]]))
      .filter((v): v is number => v !== null && Number.isFinite(v));
    if (!numbers.length) return { min: 0, max: 1 };
    // Keep the freezing reference visible on the common temperature scale.
    if (metric === 'temperature') numbers.push(0);
    const min = Math.min(...numbers),
      max = Math.max(...numbers);
    const padding = Math.max(
      (max - min) * 0.1,
      metric === 'temperature' ? 0.5 : 1,
    );
    return { min: min - padding, max: max + padding };
  });
  const x = (at: number) =>
    58 + ((Math.max(from, at) - from) / (to - from)) * plotWidth;
  const y = (n: number) =>
    224 - ((n - bounds.min) / (bounds.max - bounds.min)) * 196;
  function symbol(index: number, r: number) {
    if (index === 0)
      return `M${-r},0 a${r},${r} 0 1,0 ${r * 2},0 a${r},${r} 0 1,0 ${-r * 2},0`;
    if (index === 1) return `M${-r},${-r} H${r} V${r} H${-r} Z`;
    if (index === 2) return `M0,${-r * 1.3} L${r * 1.2},${r} H${-r * 1.2} Z`;
    if (index === 3)
      return `M0,${-r * 1.4} L${r * 1.3},0 0,${r * 1.4} ${-r * 1.3},0 Z`;
    return `M${-r},${-r} L${r},${r} M${r},${-r} L${-r},${r}`;
  }
  function axisTime(at: number) {
    return new Intl.DateTimeFormat('fi-FI', {
      timeZone: timezone,
      ...(hours <= 24
        ? ({ hour: '2-digit', minute: '2-digit' } as const)
        : ({ day: 'numeric', month: 'numeric', year: 'numeric' } as const)),
    }).format(at * 1000);
  }
  function path(points: HistoryPoint[]) {
    let result = '',
      previous: HistoryPoint | undefined;
    for (const p of points) {
      const v = p[metric];
      if (v === null) {
        previous = undefined;
        continue;
      }
      // A last sample just before/after a bucket boundary can leave an empty
      // bucket despite uninterrupted collection. Join actual source windows,
      // allowing one second for timestamp rounding; retain real missing windows.
      // Stored summaries (and older API responses) retain bucket-based gaps.
      const start = p[`${metric}_window_start`];
      const previousEnd = previous?.[`${metric}_window_end`];
      const move =
        !previous ||
        (start != null && previousEnd != null
          ? start > previousEnd + 1
          : p.at > previous.until);
      result += `${move ? 'M' : 'L'}${x(p.at)},${y(v)} `;
      previous = p;
    }
    return result;
  }
  async function load() {
    const revision = ++generation;
    controller?.abort();
    histories = [];
    failed = [];
    selected = 0;
    const ids = [...sensorIds];
    busy = ids.length > 0;
    if (!ids.length) return;
    const pending = new AbortController();
    controller = pending;
    const timer = setTimeout(() => pending.abort(), 15000);
    const start = end - hours * 3600,
      finish = end;
    try {
      const results = await Promise.allSettled(
        ids.map(async (id) => {
          const response = await fetch(
            `/api/history?sensor=${id}&from=${start}&to=${finish}`,
            {
              cache: 'no-store',
              credentials: 'same-origin',
              signal: pending.signal,
            },
          );
          if (!response.ok) throw new Error('history');
          return (await response.json()) as History;
        }),
      );
      if (revision !== generation) return;
      histories = results.flatMap((r) =>
        r.status === 'fulfilled' ? [r.value] : [],
      );
      failed = results.flatMap((r, i) =>
        r.status === 'rejected' ? [ids[i]] : [],
      );
      selected = Math.max(
        0,
        new Set(histories.flatMap((h) => h.points.map((p) => p.at))).size - 1,
      );
    } finally {
      clearTimeout(timer);
      if (revision === generation) busy = false;
    }
  }
  function toggle(id: number) {
    sensorIds = sensorIds.includes(id)
      ? sensorIds.filter((v) => v !== id)
      : sensors
          .filter((s) => s.id === id || sensorIds.includes(s.id))
          .map((s) => s.id);
    try {
      localStorage.setItem('cabin-history-sensors', JSON.stringify(sensorIds));
    } catch {
      /* Private browsing may forbid storage. */
    }
    void load();
  }
  function range(next: number) {
    hours = next;
    void load();
  }
  function move(direction: number) {
    end = Math.min(currentTime(), end + direction * hours * 3600);
    void load();
  }
  function inspect(event: PointerEvent) {
    if (!times.length) return;
    const rect = (event.currentTarget as SVGElement).getBoundingClientRect();
    const time =
      from +
      ((((event.clientX - rect.left) / rect.width) * chartWidth - 58) /
        plotWidth) *
        (to - from);
    selected = times.reduce(
      (best, at, i) =>
        Math.abs(at - time) < Math.abs(times[best] - time) ? i : best,
      0,
    );
  }
  onMount(() => {
    end = currentTime();
    sensorIds = sensors.map((s) => s.id);
    try {
      const saved: unknown = JSON.parse(
        localStorage.getItem('cabin-history-sensors') ?? 'null',
      );
      if (Array.isArray(saved) && saved.every((id) => Number.isInteger(id))) {
        const available = sensorIds.filter((id) => saved.includes(id));
        if (available.length || !saved.length) sensorIds = available;
      }
    } catch {
      /* Start with all sensors when storage is unavailable. */
    }
    ready = true;
    void load();
    return () => {
      ++generation;
      controller?.abort();
    };
  });
  $effect(() => {
    const available = sensors.map((s) => s.id);
    if (ready)
      untrack(() => {
        const next = sensorIds.filter((id) => available.includes(id));
        if (next.length !== sensorIds.length) {
          sensorIds = next;
          void load();
        }
      });
  });
</script>

<section class="history-section" aria-labelledby="history-heading">
  <div class="section-label">
    <h2 id="history-heading">Historia</h2>
    <span>Vertaa ulko- ja sisälämpötiloja</span>
  </div>
  <fieldset class="history-sensors">
    <legend>Vertailtavat anturit</legend>
    <div>
      {#each sensors as sensor, i (sensor.id)}
        <label
          class={`history-sensor series-${i % 5}`}
          class:active={sensorIds.includes(sensor.id)}
        >
          <input
            type="checkbox"
            checked={sensorIds.includes(sensor.id)}
            onchange={() => toggle(sensor.id)}
          />
          <svg class="series-swatch" viewBox="0 0 32 12" aria-hidden="true"
            ><line x1="0" x2="32" y1="6" y2="6" class="chart-line" /><path
              d={symbol(i % 5, 2.5)}
              transform="translate(16 6)"
              class="chart-point"
            /></svg
          >
          {sensor.name}
        </label>
      {/each}
    </div>
  </fieldset>
  <div class="history-controls">
    <div class="segmented" aria-label="Näytettävä mittaus">
      <button
        class:active={metric === 'temperature'}
        aria-pressed={metric === 'temperature'}
        onclick={() => (metric = 'temperature')}>Lämpötila</button
      >
      <button
        class:active={metric === 'humidity'}
        aria-pressed={metric === 'humidity'}
        onclick={() => (metric = 'humidity')}>Kosteus</button
      >
    </div>
    <div class="segmented" aria-label="Ajanjakso">
      {#each [[1, '1 h'], [6, '6 h'], [24, '24 h'], [168, '7 vrk'], [720, '30 vrk'], [8760, 'Vuosi']] as [duration, label]}
        <button
          class:active={hours === duration}
          aria-pressed={hours === duration}
          onclick={() => range(Number(duration))}>{label}</button
        >
      {/each}
    </div>
  </div>
  <div class="history-navigation">
    <button onclick={() => move(-1)} aria-label="Edellinen ajanjakso"
      >← Edellinen</button
    >
    <span>{dateTime(from, timezone)} – {dateTime(to, timezone)}</span>
    <button
      onclick={() => move(1)}
      disabled={end >= currentTime() - 60}
      aria-label="Seuraava ajanjakso">Seuraava →</button
    >
    <button
      onclick={() => {
        end = currentTime();
        void load();
      }}>Nyt</button
    >
  </div>
  {#if failed.length}
    <p class="notice" role="alert">
      Historiaa ei voitu ladata: {sensors
        .filter((s) => failed.includes(s.id))
        .map((s) => s.name)
        .join(', ')}. Näiden anturien tiedot puuttuvat vertailusta.
    </p>
    <button onclick={() => load()}>Yritä uudelleen</button>
  {/if}
  {#if !sensorIds.length}<p class="empty">
      Valitse vähintään yksi anturi. Voit vertailla useita samalla kuvaajalla.
    </p>
  {:else if busy}<p role="status">Ladataan historiaa…</p>
  {:else if times.length}
    <div class="history-chart" bind:clientWidth={chartWidth}>
      <svg
        viewBox={`0 0 ${chartWidth} 270`}
        role="img"
        aria-label={`${series.map((s) => s.sensor.name).join(', ')}: ${title}, yhteinen asteikko, ${dateTime(from, timezone)} – ${dateTime(to, timezone)}`}
        onpointermove={inspect}
        onpointerdown={inspect}
      >
        {#each [0, 1, 2, 3, 4] as tick}
          {@const n = bounds.min + ((bounds.max - bounds.min) * tick) / 4}
          <line
            x1="58"
            x2={chartRight}
            y1={y(n)}
            y2={y(n)}
            class="chart-grid"
          />
          <text x="49" y={y(n) + 4} text-anchor="end" class="chart-label"
            >{value(n)}</text
          >
        {/each}
        {#if metric === 'temperature'}
          <line
            x1="58"
            x2={chartRight}
            y1={y(0)}
            y2={y(0)}
            class="chart-zero"
          />
          <text
            x={chartRight - 5}
            y={y(0) - 5}
            text-anchor="end"
            class="chart-label">0 °C</text
          >
        {/if}
        {#each series as entry (entry.sensor.id)}
          <g
            class={`history-series ${entry.color}`}
            data-sensor-id={entry.sensor.id}
          >
            {#each entry.points as p}
              {#if p[lowKey] !== null && p[highKey] !== null}
                <line
                  x1={x(p.at)}
                  x2={x(p.at)}
                  y1={y(p[lowKey]!)}
                  y2={y(p[highKey]!)}
                  class="chart-range"
                />
              {/if}
              {#if p[metric] !== null}<path
                  d={symbol(entry.marker, 2.2)}
                  transform={`translate(${x(p.at)} ${y(p[metric]!)})`}
                  class="chart-point"
                />{/if}
            {/each}
            <path d={path(entry.points)} class="chart-line" />
          </g>
        {/each}
        {#if chosenAt !== undefined}
          <line
            x1={x(chosenAt)}
            x2={x(chosenAt)}
            y1="22"
            y2="230"
            class="chart-cursor"
          />
          {#each series as entry (entry.sensor.id)}
            {@const point = entry.byTime.get(chosenAt)}
            {#if point && point[metric] !== null}
              <path
                d={symbol(entry.marker, 5)}
                transform={`translate(${x(chosenAt)} ${y(point[metric]!)})`}
                class={`chart-dot ${entry.color}`}
              />
            {/if}
          {/each}
        {/if}
        <text x="58" y="255" class="chart-label">{axisTime(from)}</text>
        <text x={chartRight} y="255" text-anchor="end" class="chart-label"
          >{axisTime(to)}</text
        >
        <text x="12" y="18" class="chart-label">{unit}</text>
      </svg>
    </div>
    <div class="history-inspection" aria-live="polite" aria-atomic="true">
      <p class="history-time">
        Sama mittausjakso: {dateTime(Math.max(from, chosenAt), timezone)} – {dateTime(
          Math.min(to, chosenUntil),
          timezone,
        )}
      </p>
      <div class="history-values">
        {#each series as entry (entry.sensor.id)}
          {@const point = entry.byTime.get(chosenAt)}
          <div
            class={`history-value ${entry.color}`}
            data-sensor-id={entry.sensor.id}
          >
            <h3>
              <svg class="series-swatch" viewBox="0 0 32 12" aria-hidden="true"
                ><line x1="0" x2="32" y1="6" y2="6" class="chart-line" /><path
                  d={symbol(entry.marker, 2.5)}
                  transform="translate(16 6)"
                  class="chart-point"
                /></svg
              >{entry.sensor.name}
            </h3>
            {#if point && point[metric] !== null}
              <strong>{value(point[metric])} {unit}</strong>
              <span
                >Jakson alin {value(point[lowKey])} · ylin {value(
                  point[highKey],
                )}
                {unit}</span
              >
            {:else}<strong class="history-missing">Ei mittausta</strong>{/if}
            <span class="period-extremes"
              >Koko ajanjakso: alin {value(entry.minimum)} · ylin {value(
                entry.maximum,
              )}
              {unit}</span
            >
          </div>
        {/each}
      </div>
    </div>
    <label class="history-scrubber"
      >Selaa mittauksia
      <input
        type="range"
        min="0"
        max={Math.max(0, times.length - 1)}
        step="1"
        bind:value={selected}
        aria-valuetext={dateTime(chosenAt, timezone)}
      />
    </label>
    <p class="field-help">
      Kosketa kuvaajaa tai siirrä liukusäädintä. Kaikilla antureilla on sama
      aika- ja arvoasteikko. Viivat näyttävät näytteillä painotetut keskiarvot
      ja vaaleat pystyviivat pienimmät ja suurimmat arvot. Katkos tarkoittaa
      puuttuvaa tietoa.
      {#if source?.resolution === 'day'}Tarkkuus: vuorokausi (mökin paikallista
        aikaa).
      {:else}Tarkkuus: {(source?.bucket_seconds ?? 300) / 60} min.{/if}
      {#if source?.resolution !== 'detail'}Kuluva tunti tai vuorokausi täydentyy
        mittausten saapuessa.{/if}
    </p>
  {:else if !failed.length || histories.length}
    <div class="empty">
      <h3>Ei mittauksia tällä ajanjaksolla</h3>
      <p>
        Historia alkaa anturin lisäämisestä. Ensimmäiset mittaukset saapuvat
        yleensä viiden minuutin kuluessa.
      </p>
      {#if firstAvailable !== null}
        <button
          onclick={() => {
            end = Math.min(currentTime(), firstAvailable! + hours * 3600);
            void load();
          }}>Näytä ensimmäiset mittaukset</button
        >
      {/if}
    </div>
  {/if}
</section>
