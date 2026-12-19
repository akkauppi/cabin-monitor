# Current status

Updated **19 December 2026**. Each deployment snapshot describes the system on its verification date. Dated results are in [docs/evidence](docs/evidence/).

## Dependency security update, 19 December 2026

The shared validation library now uses Zod 4.6.7. The development tools also
have security updates. Both full and production-only npm audits passed locally.
Existing Workers need a separate deployment to pick up the runtime change.
See the [dependency review](docs/source-lock.md) and
[local results](docs/evidence/dependencies-20261219.json).

## Gateway D1 cleanup, 19 December 2026

Scheduled cleanup now uses expiry indexes for both the key lookup and the
outer deletion of replay receipts, hourly summaries and daily summaries.
The retention periods, site boundaries and 400-row batch limits are unchanged.

In a local test with no expired records, the three statements together read
nine rows with either 190 or 835,500 stored records. An expiry backlog can
increase reads. See the [synthetic results](docs/evidence/retention-20261219.json)
and [query plan checks](docs/history-storage.md#checking-d1-reads-during-cleanup).

## Running installation

| Item                     | Verified state                                                                             |
| ------------------------ | ------------------------------------------------------------------------------------------ |
| Bridge                   | Waveshare ESP32-S3-RLCD-4.2, ESP32-S3, 16 MiB flash, 8 MiB PSRAM                           |
| Firmware                 | **0.4.4**, authenticated signed OTA, confirmed by device and cloud at 23:49 on 4 October   |
| Sensors                  | Four configured and reporting; five per site is the tested limit                           |
| Cloud                    | Gateway, owner dashboard and family Workers; D1 migrations **0001–0007** applied           |
| Power/test               | External supply, unattended for a planned 1–3 months                                       |
| Test start               | Approximately **13:03 Europe/Helsinki, 4 October 2026**                                    |
| Cold start               | Battery removed for power cycle; cloud reported a new boot and `ESP_RST_POWERON`           |
| Last acceptance snapshot | 23:49: all four readings from the 0.4.4 boot; queue/loss/quarantine zero; no active alerts |

The owner reported WLAN and cloud OK. [Power-cycle evidence](docs/evidence/unattended-start-20261004.json) confirms the cloud side. Whether the battery was reinstalled afterward was not specified. This is a dated acceptance snapshot, not a claim that the device is currently online whenever this document is read.

The firmware 0.4.4 update restarts the continuous 48–72-hour soak from its
confirmation at **23:49 on 4 October**, reaching those milestones around 23:49
on **6–7 October**. The overall field test still began at 13:03. Neither interval
is complete until elapsed time and health/history records have been reviewed.
Use [unattended operation](docs/unattended-test.md) for the checks. Avoid
introducing unrelated deployment changes during the baseline test.

## Implemented behavior

- Continuous registered RAWv2 reception, five-minute persistence/upload by default, optional one-minute profile, and ten-second Finnish display updates. KEY cycles readable sensor and overview pages.
- USB provisioning, temporary Wi-Fi QR setup, recoverable cloud enrollment and cached configuration. Owner discovery/naming works from a phone without typing tag IDs.
- A 22,716-record flash journal with immutable retries, newest measurements ahead of backlog, persistent acknowledgements, quarantine and visible loss counters. Nominal five-sensor capacity is about 15.8 days at five-minute intervals.
- Clock provenance keeps undated windows out of current readings and dated charts. Clock changes close partial windows; startup/recovery sends fresh data promptly.
- Finnish owner/family dashboards, multi-sensor history, stored min/max and weighted means, configurable public read-only link, install shortcut and compact square UI. Owner Access sessions are configured to 720 hours.
- Detail retention of 30 days (seven at one minute), at least five years of hourly and ten years of local-day summaries. Owner cleanup preserves summaries/current readings and replay protection.
- Independent one-minute health reports, dashboard-only outage/recovery history, configurable 15-minute bridge and 20-minute sensor defaults, and five-minute scheduled checks for this installation.
- A 45-second task watchdog and authenticated RSA-3072-signed OTA with one attempt per request, inactive-slot writes, startup validation and rollback. Hardware Secure Boot/eFuse anti-rollback remain disabled.

With one bridge's 30-day health history, the five-sensor local capacity model is **139.2 MB** at the normal profile or **319.0 MB** at one minute. Both fit the 350 MB planning ceiling inside the reviewed 500 MB Free database limit. Storage modeling does not establish remote CPU or daily read/write headroom. [Capacity evidence](docs/evidence/capacity-operations.json) and [platform constraints](docs/assumptions.md).

The owner and family charts were corrected at **13:46 Europe/Helsinki on 4 October**: five-minute bucket rounding had created apparent gaps despite continuous collection. Detailed charts now check the contributing collection windows for each metric. Live verification removed one false gap per sensor from the saved audit interval while preserving all stored aggregate values and actual collection breaks. The bridge and database schema were unchanged. [Chart correction evidence](docs/evidence/chart-continuity-20261004.json).

A follow-up verified at **14:06** corrected the latest endpoint and live updates.
Detailed comparison buckets now use collection ends shared by the sensors, while
points use their recorded observation times. One latest point had been plotted
296 seconds too far left. All four latest readings now share the correct
inspection period. The current-period chart follows new readings, preserves an
older inspected point, retries failed refreshes and advances during an outage;
browsing historical ranges pauses following. [Latest-point evidence](docs/evidence/chart-latest-20261004.json).

The evening investigation found a separate firmware scheduling issue: collection
remained on 300-second boundaries while uploads arrived a median 308 seconds
apart. Completed windows waited 4–307 seconds before reaching the cloud, causing
frequent **Odottaa päivitystä** labels. Firmware 0.4.4 wakes a successfully drained
uploader when new durable records are available; retry and backlog deadlines
remain enforced. It was installed and confirmed through authorized OTA while
unattended. Observation timestamps, warning thresholds, database schema and
journal/configuration formats were unchanged. [Upload timing and OTA evidence](docs/evidence/upload-timing-20261004.json).

UTC storage and monotonic firmware timers remain independent of daylight-saving
changes. Tests cover separate repeated-hour summaries, one 25-hour autumn day,
23-hour spring days and latest-reading order. Owner/family timestamps now show
the UTC offset so the two local 03:30 readings are distinguishable. The physical
autumn transition remains in the future; see [clock validation](docs/time.md).

The 5 October family UI update keeps readings, measurement ages, sensor selection
and the comparison chart visible. Tapping an age opens measurement details;
**Arvot ja ääriarvot**, **Kuvaajan ohje** and **Valikko** reveal secondary content.
Waiting, stale, clock and failed-refresh warnings remain visible. This changes
the web views only; the bridge stays on 0.4.4 and its continuous soak continues.

The same maintenance task pins patched development dependencies, Undici 7.29.1
and Sharp 0.35.4, under the existing Cloudflare tools. The registry audit reports
zero known vulnerabilities, including the three previously reported high-severity
findings. Native image processing and the existing license checks passed. See
[family UI and dependency evidence](docs/evidence/family-ui-security-20261005.json)
and the [dependency review record](docs/source-lock.md).

## Responsive month graph, 5 October 2026

The 5 October deployment adds a responsive 30-day daily-mean/min–max envelope
shared by owner and family views. Clean value ticks, width-aware date labels,
faint incomplete-day shading and day inspection reduce clutter while retaining
extremes, gaps and multiple sensors. A narrow week view also selects daily
summaries. Owner and family Workers were deployed at the owner's request and
verified at **19:52 Europe/Helsinki**. All four sensors return daily summaries;
live family checks at 360, 768 and 1280 pixels passed without overflow or browser
errors. Day inspection works, and owner pages/APIs/assets still return an Access
challenge. The bridge remains on 0.4.4; no gateway, schema or field-unit change
was made. See [history behavior](docs/history-storage.md),
[local validation](docs/validation.md#responsive-month-chart-5-october-2026) and
[deployment evidence](docs/evidence/history-envelope-deployment-20261005.json).

## Verification completed

| Check                      | Result and scope                                                                                                                                          |
| -------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Web/backend                | 71 tests passed, including repeated-hour ingestion, retries, extrema and latest-reading order                                                             |
| Browser                    | All 16 cases passed, including owner/family repeated-hour inspection and existing live-history tests; deployed family phone-width verification passed     |
| TypeScript/Svelte          | Zero errors or warnings; application build passed                                                                                                         |
| Python tools               | 18 tests passed: five setup/backup and 13 USB client tests                                                                                                |
| Firmware host              | Parser, clock/RTC model, journal power-cut model, actor selection, discovery, setup QR/socket and Finnish views passed; wire/schema and ACK suites passed |
| Firmware target            | Signed 0.4.4 built with pinned ESP-IDF v5.5.2; signature verified; image fits with 62% app-slot space free                                                |
| Watchdog on device         | Suspended uploader caused task-watchdog reset; cloud recovery in 66.9 seconds                                                                             |
| Wi-Fi on device            | 90-second interruption recovered in 93.2 seconds, same boot, measurements continued                                                                       |
| OTA on device              | Earlier bench rollback passed; unattended 0.4.4 confirmed after dated measurements from the new boot                                                      |
| External-supply cold start | Passed with battery disconnected; all four current-boot readings verified in cloud                                                                        |
| Backup rehearsal           | Private database snapshots restored locally with integrity/content checks; full-flash backup retained privately                                           |

See [release evidence](docs/evidence/unattended-20261004.json) and the [validation ledger](docs/validation.md). Compiled code, simulations and browser screenshots do not substitute for physical or elapsed-time evidence.

## Remaining work and known limits

- Finish the initial soak and planned field run; measure long-term memory, resets, radio coverage, queue recovery and cloud usage.
- Physically retest the corrected Android HTTP setup portal. QR, association/DHCP and timeout were observed; the owner used USB before the browser fix was retested.
- Measure RTC drift/backup, battery voltage calibration/endurance/charging behavior, prolonged outages and power cuts at actual flash-write boundaries. One successful cold start does not cover every power failure.
- Rehearse restore to a separate remote D1 database and arrange independent backups. Local restore tests and existing private snapshots are not scheduled off-account backups.
- Temperature/humidity cloud-rule evaluation, email/Telegram/push delivery, floor-plan editing, history export and archived-sensor browsing are not implemented. The legacy `evaluation_work` table has no temperature-rule consumer; health alerts are implemented separately.
- The owner selected Web Push on 5 October. The [documented plan](docs/web-push-plan.md) specifies hysteresis, trigger/recovery persistence, missing-data handling, durable delivery, invitation-based enrollment and rollout tests. This is a design proposal only: no notification code, migrations, subscriptions or deployment changes have been made.
- Headless collector firmware and remote-collector readings on the RLCD remain future work. Do not raise the five-sensor limit without renewed capacity and device validation.
- Original source is MIT licensed; third-party licenses remain separate. Repository setup and CI runs are visible in [GitHub](https://github.com/akkauppi/cabin-monitor) and [Actions](https://github.com/akkauppi/cabin-monitor/actions). The deployment workflow remains a disabled scaffold requiring OTA artifact staging and family deployment support.

Local builds and documentation can be changed independently of the running installation. Private deployment configuration, signing keys, raw evidence and backups remain in ignored `.local/`; their absence in a clone is intentional.
