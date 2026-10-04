# Architecture

Cabin Monitor is an independent deployment with three Worker boundaries and one D1 database. [STATUS.md](../STATUS.md) records the deployed version and acceptance results. The local harness uses the same application code with synthetic identities and an ephemeral database.

```mermaid
flowchart LR
  Tags[Ruuvi RAWv2 tags] --> Bridge[ESP32-S3 acquisition]
  Bridge --> Display[Finnish RLCD views]
  Bridge --> Journal[Durable flash journal]
  Journal --> Gateway[Gateway Worker: device token]
  Bridge -->|Health and control polls| Gateway
  Gateway --> DB[(D1)]
  Owner[Owner or invited viewer] --> Access[Cloudflare Access]
  Access --> Dashboard[Dashboard Worker: JWT and site role]
  Dashboard --> DB
  Family[Family browser] --> Shared[Family Worker: enabled read-only link]
  Shared --> DB
  Gateway -->|Assigned authenticated download| Assets[Signed OTA assets]
```

## Runtime responsibilities

| Component        | Responsibility and boundary                                                                                                                                                                                       |
| ---------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Firmware         | Passive NimBLE acquisition, local display, clock provenance, persistent queue, Wi-Fi recovery and bounded HTTPS. Hardware support is isolated from portable C modules.                                            |
| Gateway Worker   | Individual device authentication; enrollment, configuration, discovery, ingestion and health. Serves only the device's active assigned firmware image. Human login redirects do not belong here.                  |
| Dashboard Worker | Exact-host check, trusted Access signature/issuer/audience validation and database role resolution before all responses, including assets. Admin mutations also require same Origin and explicit mutation intent. |
| Family Worker    | Exact host and owner-controlled D1 switch checked for every response. Public read-only current/history data omit private site names, hardware identities and diagnostics.                                         |
| D1               | Stable site/gateway/sensor identities, immutable observations, monotonic latest state, transactional summaries, replay receipts, bounded health/events and one current OTA request per bridge.                    |
| Static assets    | Shared Svelte bundle and signed firmware files. Worker-first routing enforces the appropriate authorization; firmware files do not consume D1 storage.                                                            |

Sensor discovery is explicit. The owner requests a temporary scan, chooses tags and saves names/assignments. Neighbors never become monitored history through discovery alone. There are up to five enabled sensors per site, including the zero-assignment enrollment state. Local-only firmware mode uses saved local assignments and creates no cloud observation journal.

The server owns enrolled sensor configuration. The bridge validates and persists an entire newer configuration before using it, keeps it offline, and preserves old queued observations when assignments change. Each tag has one authoritative collector. Multiple cloud gateway identities are supported; other headless board firmware and displaying remote collectors' readings on the RLCD remain unimplemented.

## Measurement and persistence invariants

Acquisition time, BLE packet reception, cloud record receipt and gateway contact are separate clocks. A repeated advertisement advances packet reception without making a frozen measurement fresh. Boot identity and monotonic offsets remain available when UTC is unknown. The firmware closes a partial window on a clock-generation change; the next window uses the new anchor. Undated data never receives fabricated wall time during upload.

Each observation's identity and content stay unchanged across retries. Schema validation, SQL constraints and triggers enforce site/sensor scope and immutable deduplication. New history, latest state, evaluation work and hourly/daily summaries commit together. Only explicit committed-record acknowledgements permit journal removal; partial rejection does not block unrelated valid records. Current readings advance only for newer valid measurement timestamps.

Normal measurement/upload windows are 300 seconds; an explicit 60-second profile is supported. Local reception and ten-second display updates are independent. After startup/reconnection, current measurements take priority over old backlog, with bounded partial-window creation and two-second backlog draining. [Protocol](protocol.md), [journal](journal.md) and [clock](time.md) define exact limits.

The visible browser polls once a minute and uses server time. At the normal profile, readings are fresh through seven minutes, waiting through eleven, then stale. The local S3 measurement-age threshold stays five minutes because it sees BLE directly. Neither health heartbeats nor receipt of old backlog freshen a sensor.

## History, retention and capacity

Both browser views compare temperature or humidity across sensors on shared axes. Gaps stay gaps; means use sample sums/counts and minima/maxima preserve observed extremes. Hour buckets use UTC; daily buckets use the site's IANA timezone, including 23/25-hour days.

Migrations 0005–0006 provide stored summaries and bounded retention: 30-day detail (seven days at one minute), at least five-year hours and ten-year days. Latest readings are pinned, and compact receipts prevent old retries from double-counting after detail deletion. Owner cleanup advances only the detail cutoff after preview/confirmation. See [history storage](history-storage.md) before changing these invariants or backfilling an older database.

The five-sensor model including one bridge's diagnostic history is 139.2 MB at five-minute uploads or 319.0 MB at one minute. Both fit the 350 MB planning ceiling. D1 daily write/read accounting, Worker CPU and account-wide usage remain separate deployment measurements. [Capacity evidence](evidence/capacity-operations.json) and [platform assumptions](assumptions.md).

## Health, alerts and updates

Migration 0007 adds independent one-minute heartbeats, five-minute health buckets retained for 30 days, outage/recovery transitions retained for 90 days (at most 500/site), and one current update job per bridge. The gateway cron runs every five minutes. Operations monitoring rotates one gateway per invocation to bound D1 queries; therefore a multi-gateway installation needs a separate alert-latency review.

The defaults alert after 15 minutes without bridge contact or 20 minutes without a sensor measurement. Owner settings are configurable. Bridge outages suppress new duplicate sensor alerts; recovery requires actual fresh measurements. Alerts are visible in the owner dashboard only. Temperature/humidity dwell rules and external delivery are separate unimplemented work; the legacy `evaluation_work` table is not the health-alert engine.

The [Web Push plan](web-push-plan.md) describes proposed cloud evaluation, hysteresis, durable delivery and a separate invitation-protected notification boundary. It is not part of the deployed architecture, and needs no bridge firmware changes.

Firmware uses a 45-second task watchdog, bounded network retries and a persisted OTA attempt ID. A signed update is written to the inactive slot, verified for TLS/hash/signature/image identity and accepted only after at least 90 seconds, healthy tasks and a dated current-boot cloud acknowledgement. Failed startup or a reset while pending can return to the previous validated image. [Unattended operation](unattended-test.md) records the actual on-device tests and remaining soak limits.

## Future work

Floor-plan assets/editing, authenticated exports, archived-sensor browsing, external notification delivery, scheduled independent backups and a separate remote D1 restore rehearsal remain outside the current implementation. Add services and schemas only for an authorized requirement; current monitoring uses no MQTT broker, VM, R2 bucket or always-running host computer.
