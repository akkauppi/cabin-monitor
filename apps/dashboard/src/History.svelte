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
    updateKey = '',
    compact = false,
  }: {
    sensors: { id: number; name: string }[];
    timezone?: string;
    serverTime?: number;
    updateKey?: string;
    compact?: boolean;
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
  let followingLatest = $state(true);
  let inspectionOpen = $state(false);
  let loadedKey = '';
  let controller: AbortController | undefined;
  let generation = 0;
  let chartRect = $state<DOMRectReadOnly>();
  const chartWidth = $derived(chartRect?.width ?? 640);
  // Prefer calendar-day summaries once hourly curves crowd the available plot.
  const daily = $derived(
    hours >= 336 || (hours > 24 && hours > Math.max(180, chartWidth - 86) / 2),
  );
  let loadedDaily = false;
  const chartRight = $derived(chartWidth - 28);
  const plotWidth = $derived(chartWidth - 86);
  const currentTime = () => serverTime ?? Math.floor(Date.now() / 1000);
  const unit = $derived(metric === 'temperature' ? '°C' : '%');
  const title = $derived(
    metric === 'temperature' ? 'Lämpötila' : 'Ilmankosteus',
  );
  const source = $derived(histories[0]);
  const from = $derived(source?.from ?? end - hours * 3600);
  const to = $derived(Math.min(source?.to ?? end, currentTime() + 1));
  const times = $derived(
    [...new Set(histories.flatMap((h) => h.points.map((p) => p.at)))].sort(
      (a, b) => a - b,
    ),
  );
  const envelope = $derived(source?.resolution === 'day');
  const showMarkers = $derived(!envelope && times.length <= plotWidth / 12);
  const chosenAt = $derived(times[Math.min(selected, times.length - 1)]);
  const lowKey = $derived(
    `${metric}_min` as 'temperature_min' | 'humidity_min',
  );
  const highKey = $derived(
    `${metric}_max` as 'temperature_max' | 'humidity_max',
  );
  const observedKey = $derived(
    `${metric}_observed_at` as
      'temperature_observed_at' | 'humidity_observed_at',
  );
  const windowStartKey = $derived(
    `${metric}_window_start` as
      'temperature_window_start' | 'humidity_window_start',
  );
  const windowEndKey = $derived(
    `${metric}_window_end` as 'temperature_window_end' | 'humidity_window_end',
  );
  const pointAt = (point: HistoryPoint) =>
    source?.resolution === 'detail'
      ? (point[observedKey] ?? point.at)
      : (point.at + Math.min(point.until, currentTime() + 1)) / 2;
  const partial = (point: HistoryPoint) => point.until > currentTime();
  // Stepped bands retain each period's true extrema, without smoothing them
  // into invented intermediate values. Missing periods remain separate polygons.
  function band(points: HistoryPoint[]) {
    const runs: HistoryPoint[][] = [];
    for (const point of points) {
      if (point[lowKey] == null || point[highKey] == null) {
        runs.push([]);
        continue;
      }
      const previous = runs.at(-1)?.at(-1);
      if (!previous || point.at > previous.until) runs.push([]);
      runs.at(-1)!.push(point);
    }
    return runs
      .filter((run) => run.length)
      .map((run) => {
        const edge = (p: HistoryPoint, key: typeof lowKey | typeof highKey) =>
          `${x(p.at)},${y(p[key]!)} L${x(Math.min(p.until, currentTime() + 1))},${y(p[key]!)}`;
        return `M${run.map((p) => edge(p, highKey)).join(' L')} L${[...run]
          .reverse()
          .map(
            (p) =>
              `${x(Math.min(p.until, currentTime() + 1))},${y(p[lowKey]!)} L${x(p.at)},${y(p[lowKey]!)}`,
          )
          .join(' L')} Z`;
      })
      .join(' ');
  }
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
  const chosenPoints = $derived(
    series
      .map((s) => s.byTime.get(chosenAt))
      .filter((p): p is HistoryPoint => !!p && p[metric] !== null),
  );
  const chosenFrom = $derived(
    chosenPoints.length
      ? Math.min(...chosenPoints.map((p) => p[windowStartKey] ?? p.at))
      : chosenAt,
  );
  const chosenUntil = $derived(
    chosenPoints.length
      ? Math.max(...chosenPoints.map((p) => p[windowEndKey] ?? p.until))
      : chosenAt,
  );
  const chosenPosition = $derived(
    chosenPoints.length ? Math.max(...chosenPoints.map(pointAt)) : chosenAt,
  );
  const inspectionTimes = $derived(
    times
      .map((at) => ({
        at,
        position: Math.max(
          ...series.map((s) => {
            const p = s.byTime.get(at);
            return p && p[metric] !== null ? pointAt(p) : -Infinity;
          }),
        ),
      }))
      .map((t) => ({
        ...t,
        position: Number.isFinite(t.position) ? t.position : t.at,
      })),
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
    if (!numbers.length) return { min: 0, max: 1, step: 0.25 };
    // Keep the freezing reference visible on the common temperature scale.
    if (metric === 'temperature') numbers.push(0);
    const min = Math.min(...numbers),
      max = Math.max(...numbers);
    const padding = Math.max(
      (max - min) * 0.1,
      metric === 'temperature' ? 0.5 : 1,
    );
    const target = (max - min + 2 * padding) / 4;
    const magnitude = 10 ** Math.floor(Math.log10(target));
    const step =
      [1, 2, 5, 10].find((n) => n * magnitude >= target)! * magnitude;
    return {
      min: Math.floor((min - padding) / step) * step,
      max: Math.ceil((max + padding) / step) * step,
      step,
    };
  });
  const ticks = $derived(
    Array.from(
      { length: Math.round((bounds.max - bounds.min) / bounds.step) + 1 },
      (_, i) => bounds.min + i * bounds.step,
    ),
  );
  const x = (at: number) =>
    58 + ((Math.min(to, Math.max(from, at)) - from) / (to - from)) * plotWidth;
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
        ? ({
            hour: '2-digit',
            minute: '2-digit',
            timeZoneName: 'shortOffset',
          } as const)
        : ({
            day: 'numeric',
            month: 'numeric',
            ...(hours >= 8760 ? { year: 'numeric' } : {}),
          } as const)),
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
      result += `${move ? 'M' : 'L'}${x(pointAt(p))},${y(v)} `;
      previous = p;
    }
    return result;
  }
  async function load(background = false) {
    loadedDaily = daily;
    const revision = ++generation;
    controller?.abort();
    loadedKey = updateKey;
    if (!background) {
      histories = [];
      failed = [];
      selected = 0;
    }
    const ids = [...sensorIds];
    busy = !background && ids.length > 0;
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
            `/api/history?sensor=${id}&from=${start}&to=${finish}${daily ? '&resolution=day' : ''}`,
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
      const inspected = chosenAt;
      const atLatest = selected >= times.length - 1;
      histories = results.flatMap((r) =>
        r.status === 'fulfilled' ? [r.value] : [],
      );
      failed = results.flatMap((r, i) =>
        r.status === 'rejected' ? [ids[i]] : [],
      );
      const nextTimes = [
        ...new Set(histories.flatMap((h) => h.points.map((p) => p.at))),
      ].sort((a, b) => a - b);
      selected = Math.max(
        0,
        background && !atLatest
          ? nextTimes.indexOf(inspected)
          : nextTimes.length - 1,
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
    if (followingLatest) end = currentTime() + 1;
    void load();
  }
  function move(direction: number) {
    const latest = currentTime() + 1;
    end = Math.min(latest, end + direction * hours * 3600);
    followingLatest = end >= latest;
    void load();
  }
  function zoomDay() {
    const start = chosenFrom;
    end = Math.min(currentTime() + 1, chosenUntil);
    // A Finnish calendar day may contain 23 or 25 hours. Keep its exact bounds.
    hours = (end - start) / 3600;
    followingLatest = end >= currentTime() + 1;
    void load();
  }
  function goToNow() {
    followingLatest = true;
    // The API's upper bound is exclusive; include readings from this second.
    end = currentTime() + 1;
    void load();
  }
  function inspect(event: PointerEvent) {
    if (!times.length) return;
    if (compact && !inspectionOpen) {
      if (event.type !== 'pointerdown') return;
      inspectionOpen = true;
    }
    const rect = (event.currentTarget as SVGElement).getBoundingClientRect();
    const time =
      from +
      ((((event.clientX - rect.left) / rect.width) * chartWidth - 58) /
        plotWidth) *
        (to - from);
    selected = inspectionTimes.reduce(
      (best, point, i) =>
        Math.abs(point.position - time) <
        Math.abs(inspectionTimes[best].position - time)
          ? i
          : best,
      0,
    );
  }
  onMount(() => {
    end = currentTime() + 1;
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
    const key = updateKey;
    const time = serverTime;
    if (ready)
      untrack(() => {
        // Follow the existing current-reading poll, without another timer or
        // repeated history queries for every unchanged minute poll. Advance at
        // least every five minutes so a real outage grows visibly at the right.
        // Keep older browsed ranges fixed; retry failures on the next poll.
        const latest = (time ?? currentTime()) + 1;
        if (
          followingLatest &&
          (key !== loadedKey || failed.length || latest - end >= 300)
        ) {
          end = latest;
          void load(true);
        }
      });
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
  $effect(() => {
    const requested = daily;
    if (ready)
      untrack(() => {
        if (requested !== loadedDaily) void load(true);
      });
  });
</script>

<section
  class="history-section"
  aria-labelledby="history-heading"
  bind:contentRect={chartRect}
>
  <div class="section-label">
    <h2 id="history-heading">Historia</h2>
    {#if !compact}<span>Vertaa ulko- ja sisälämpötiloja</span>{/if}
  </div>
  <fieldset class="history-sensors">
    <legend class:visually-hidden={compact}>Vertailtavat anturit</legend>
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
    <span class:visually-hidden={compact && followingLatest}
      >{dateTime(from, timezone)} – {dateTime(to, timezone)}</span
    >
    <button
      onclick={() => move(1)}
      disabled={end >= currentTime() - 60}
      aria-label="Seuraava ajanjakso">Seuraava →</button
    >
    <button aria-pressed={followingLatest} onclick={goToNow}>Nyt</button>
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
    <div class="history-chart">
      {#if envelope}<p class="chart-summary">
          Vuorokausikeskiarvo <span
            >· alin–ylin{' '}{#if source?.points.some(partial)}
              · tänään kesken{/if}</span
          >
        </p>{/if}
      <svg
        viewBox={`0 0 ${chartWidth} 270`}
        role="img"
        aria-label={`${series.map((s) => s.sensor.name).join(', ')}: ${title}, yhteinen asteikko, ${dateTime(from, timezone)} – ${dateTime(to, timezone)}`}
        onpointermove={inspect}
        onpointerdown={inspect}
      >
        {#each ticks as n}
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
            {#if envelope}
              <path
                d={band(entry.points.filter((p) => !partial(p)))}
                class="chart-band"
              />
              <path
                d={band(entry.points.filter(partial))}
                class="chart-band chart-partial"
              />
            {/if}
            {#each entry.points as p}
              {#if !envelope && p[lowKey] !== null && p[highKey] !== null}
                <line
                  x1={x(pointAt(p))}
                  x2={x(pointAt(p))}
                  y1={y(p[lowKey]!)}
                  y2={y(p[highKey]!)}
                  class="chart-range"
                />
              {/if}
              {#if (showMarkers || partial(p)) && p[metric] !== null}<path
                  d={symbol(entry.marker, 2.2)}
                  transform={`translate(${x(pointAt(p))} ${y(p[metric]!)})`}
                  data-at={pointAt(p)}
                  class="chart-point"
                  class:chart-partial={envelope && partial(p)}
                />{/if}
            {/each}
            <path d={path(entry.points)} class="chart-line" />
          </g>
        {/each}
        {#if chosenAt !== undefined}
          <line
            x1={x(chosenPosition)}
            x2={x(chosenPosition)}
            y1="22"
            y2="230"
            class="chart-cursor"
          />
          {#each series as entry (entry.sensor.id)}
            {@const point = entry.byTime.get(chosenAt)}
            {#if point && point[metric] !== null}
              <path
                d={symbol(entry.marker, 5)}
                transform={`translate(${x(pointAt(point))} ${y(point[metric]!)})`}
                class={`chart-dot ${entry.color}`}
              />
            {/if}
          {/each}
        {/if}
        {#if chartWidth >= 500}
          {#each Array.from({ length: Math.max(0, Math.floor(plotWidth / 140) - 1) }, (_, i) => i + 1) as tick}
            {@const at =
              from + ((to - from) * tick) / Math.floor(plotWidth / 140)}
            <text x={x(at)} y="255" text-anchor="middle" class="chart-label"
              >{axisTime(at)}</text
            >
          {/each}
        {/if}
        <text x="58" y="255" class="chart-label">{axisTime(from)}</text>
        <text x={chartRight} y="255" text-anchor="end" class="chart-label"
          >{axisTime(to)}</text
        >
        <text x="12" y="18" class="chart-label">{unit}</text>
      </svg>
    </div>
    {#snippet inspection()}
      <div class="history-inspection" aria-live="polite" aria-atomic="true">
        <p class="history-time">
          Sama mittausjakso: {dateTime(chosenFrom, timezone)} – {dateTime(
            chosenUntil,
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
                <svg
                  class="series-swatch"
                  viewBox="0 0 32 12"
                  aria-hidden="true"
                  ><line x1="0" x2="32" y1="6" y2="6" class="chart-line" /><path
                    d={symbol(entry.marker, 2.5)}
                    transform="translate(16 6)"
                    class="chart-point"
                  /></svg
                >{entry.sensor.name}
              </h3>
              {#if point && point[metric] !== null}
                <strong>{value(point[metric])} {unit}</strong>
                {#if source?.resolution !== 'detail' && partial(point)}<span
                    >Kuluva jakso · kesken</span
                  >{/if}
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
      {#if envelope}<button onclick={zoomDay}>Näytä päivän mittaukset</button
        >{/if}
      <label class="history-scrubber"
        >Selaa mittauksia
        <input
          type="range"
          min="0"
          max={Math.max(0, times.length - 1)}
          step="1"
          bind:value={selected}
          aria-valuetext={dateTime(chosenPosition, timezone)}
        />
      </label>
    {/snippet}
    {#if compact}
      <details class="history-details explanation" bind:open={inspectionOpen}>
        <summary>Arvot ja ääriarvot</summary>
        {@render inspection()}
      </details>
    {:else}{@render inspection()}{/if}
    {#snippet chartHelp()}
      <p class="field-help">
        Kosketa kuvaajaa tai siirrä liukusäädintä. Kaikilla antureilla on sama
        aika- ja arvoasteikko. Viivat näyttävät näytteillä painotetut keskiarvot
        ja {envelope ? 'varjostus' : 'vaaleat pystyviivat'} pienimmät ja suurimmat
        arvot. Varjostus kuvaa havaittua vaihtelua. Katkos tarkoittaa puuttuvaa tietoa.
        {#if followingLatest}Kuvaaja päivittyy uusien mittausten mukana.{/if}
        {#if source?.resolution === 'detail'}Viiva päättyy viimeisimpään
          saapuneeseen havaintoon.{/if}
        {#if source?.resolution === 'day'}Tarkkuus: vuorokausi (sivuston
          paikallista aikaa).
        {:else}Tarkkuus: {(source?.bucket_seconds ?? 300) / 60} min.{/if}
        {#if source?.resolution !== 'detail'}Kuluva tunti tai vuorokausi
          täydentyy mittausten saapuessa.{/if}
      </p>
    {/snippet}
    {#if compact}
      <details class="chart-help explanation">
        <summary>Kuvaajan ohje</summary>
        {@render chartHelp()}
      </details>
    {:else}{@render chartHelp()}{/if}
  {:else if !failed.length || histories.length}
    <div class="empty">
      <h3>Ei mittauksia tällä ajanjaksolla</h3>
      <p>
        {#if !compact}Historia alkaa anturin lisäämisestä.{/if}
        Ensimmäiset mittaukset saapuvat yleensä viiden minuutin kuluessa.
      </p>
      {#if firstAvailable !== null}
        <button
          onclick={() => {
            end = Math.min(currentTime() + 1, firstAvailable! + hours * 3600);
            followingLatest = end >= currentTime() + 1;
            void load();
          }}>Näytä ensimmäiset mittaukset</button
        >
      {/if}
    </div>
  {/if}
</section>
