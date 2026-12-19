# Validation ledger

Updated **19 December 2026**. Each entry describes its test environment and
the checks completed on that date. See [current status](../STATUS.md) for
readiness and [CONTRIBUTING.md](../CONTRIBUTING.md) for commands.

## Dependency security update, 19 December 2026

A clean install passed both npm audits, the license check, type checking,
all 73 application tests, all 19 browser tests and the production build.
The [local validation record](evidence/dependencies-20261219.json) lists
the versions, audit scope and checks. Deployment is a separate step.

## Responsive month chart, 5 October 2026

Local source now requests stored daily summaries for the 30-day view and draws
weighted means over faint stepped min–max envelopes. Missing days break both
shapes; unfinished days are lighter and marked incomplete. Value ticks use clean
intervals, dense point markers are omitted and date-label density follows the
measured plot width. The week uses days on narrow plots and the existing detail
resolution on wide plots. Day inspection requests actual calendar bounds rather
than assuming every day is 24 hours.

The local Chromium harness renders synthetic 30-day outside/inside histories
at 360, 768 and 1280 pixels for owner and family access. Screenshots were reviewed
for two-sensor comparison and five-sensor overlap; they remain ignored under
`.local/history-30-day-*.png`. Regression checks cover gaps, incomplete periods,
inspection, width changes, day query bounds and 23-/25-hour DST days. Backend
coverage proves `resolution=day` reads saved sums/counts and extrema after source
observations are deleted; invalid/repeated resolution parameters are rejected.

The dated [local evidence](evidence/history-envelope-20261005.json) records
executed checks and their scope. These are simulated month-long histories,
not a month of field data. No deployment, remote database mutation, migration,
firmware update or bridge restart was performed. Year views still use daily
summaries; weekly aggregation remains future work.

The owner then explicitly requested commit, deployment and push. The owner and
family Workers were deployed from source commit `25df12c` with pinned Wrangler
4.116.0 and verified at 19:52 Europe/Helsinki. All four live sensors returned two
daily periods with means inside their recorded extrema. Family chart rendering,
inspection and day drill-down passed at 360, 768 and 1280 pixels with no overflow
or browser errors. Anonymous owner `/`, `/api/current`, `/api/me` and the new
JavaScript asset returned Access challenges; the family owner-health route
returned 404. [Deployment evidence](evidence/history-envelope-deployment-20261005.json)
records version IDs and sanitized checks. This did not deploy the gateway or
change the database, firmware or unattended bridge. Authenticated owner rendering
was covered locally; the live check verified its unauthenticated boundary.

## Family view and dependency maintenance, 5 October 2026

The family view removes repeated healthy labels, duplicate headings and the
footer. Measurement ages open details; chart inspection, extrema and help start
collapsed. The installation action and interpretation notes are under **Valikko**.
Current values, multi-sensor selection, chart controls and stale/clock/network
warnings stay available without opening help. Secondary controls use larger text.

The exact lockfile now selects Undici 7.29.1 and Sharp 0.35.4 through scoped
Miniflare overrides. Wrangler, Miniflare and Worker compatibility dates are
unchanged. Only these two dependencies and Sharp platform packages changed
versions. `npm audit --json` reported zero vulnerabilities at review time.
Fourteen changed license/integrity records were verified against the npm
registry; `npm run licenses` passed with the existing 26 exact tool-only
exceptions. Sharp's native PNG round trip passed with libvips 8.18.6 and
libheif 1.23.2.

The application suite passed all **71 tests** with the patched runtime. All
**16 browser cases** passed: the full run passed 15, and the remaining family
case passed after its interaction was updated to open the newly collapsed help.
Coverage includes keyboard expansion, chart-tap inspection, install fallback,
family revocation, visible stale/future-clock/failed-refresh warnings, repeated
DST hours and live-history following. The production build passed. Dated
[evidence](evidence/family-ui-security-20261005.json) records final checks and
deployment verification. No firmware update, reboot, database migration or
field-device fault injection belongs to this task.

## Bench release: 0.4.3

[Release evidence](evidence/unattended-20261004.json) records hashes, test scope and deployment versions. The full application run passed 67 tests; a later focused operations run passed six, including one new sensor-replacement case. Ten Playwright cases, 18 Python tests and TypeScript/Svelte checks passed. The signed firmware and web builds passed.

| Area             | Verified result                                                                                                                                                        | Limit                                                                    |
| ---------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------ |
| Worker/auth/data | Ingestion/retries, enrollment/configuration, role/site/CSRF isolation, discovery, history, retention, health and assigned OTA cases passed against local Workers/D1    | Local tests do not measure account quota exhaustion or cloud CPU         |
| Browser          | Finnish owner/family comparison, gaps, freshness, mobile layout, install fallback, cleanup and health/update confirmation passed                                       | Native Android installation was not physically tested                    |
| Firmware core    | Actual C parser, clock/RTC transport model, discovery, setup QR/socket and Finnish 0–5 sensor layouts passed with sanitizers                                           | Models do not reproduce all radio/FreeRTOS/flash timing                  |
| Journal/actor    | 21,600 records retained for the 72-hour five-sensor/one-minute target; 22,716 capacity; append/ack/reclaim fault models, current-first selection and quarantine passed | Real flash power cuts at each write boundary remain untested             |
| Wire/setup/ACK   | Actual C serialization checked against shared schema; configuration/NVS model and bounded ACK cases passed                                                             | Modeled NVS is not a physical durability test                            |
| Target build     | ESP-IDF v5.5.2, signed 0.4.3 image, 1,183,744 bytes, 62% application slot free                                                                                         | Compilation alone proves no electrical behavior                          |
| Backup/migration | Private pre-migration exports restored locally; integrity, foreign keys and preservation checked before live migrations                                                | Separate remote D1 restore and scheduled independent backups remain open |

## Web history correction, 4 October 2026

After the firmware release, the owner and family Workers received a chart-only
behavior correction. A last sample near a five-minute boundary could create an
empty chart bucket despite consecutive source windows. Detailed history now
includes metric-specific collection bounds, and the chart uses those bounds
for continuity. Stored aggregates, retention, schema and bridge firmware were
unchanged; genuine collection breaks remain visible.

The updated application passed **69 backend tests**, TypeScript/Svelte checks
and its production build. Four focused Playwright cases passed: existing family
access/history, multi-sensor comparison, and new owner/family regressions for
bucket jitter, genuine breaks and metric-specific missing data. Chromium was
already installed at a custom path; the successful browser command used
`PLAYWRIGHT_BROWSERS_PATH=/tmp/cabin-playwright npx playwright test --grep 'chart connects|comparison uses|Finnish family link'`.

Live read-only verification matched every pre-existing aggregate in the saved
audit interval and removed one false gap per sensor after the power cycle. A
390-pixel-wide live family browser rendered all four last-hour series with the
expected collection breaks, no overflow and no browser errors. Owner behavior
was browser-tested locally; both Worker deployments completed. See
[dated web evidence](evidence/chart-continuity-20261004.json).

## Latest history point and live refresh, 4 October 2026

The follow-up at **14:06 Europe/Helsinki** corrects two limits of the first
chart fix: points were still drawn at rounded bucket starts, and history did
not follow the current-reading poll. Read-time detail grouping now uses the
collection end shared by sensors; plotting uses each metric's recorded
observation time. The original observations and stored hourly/daily summaries
remain unchanged. A live query includes the server's current second using an
exclusive upper bound one second later.

The full backend run passed **69 tests**, including aligned sensor windows,
precise endpoint timestamps, genuine metric gaps, weighted means and the
exclusive range boundary. TypeScript/Svelte checks and the production build
passed. Twelve existing Playwright cases passed in the broad run. The two new
owner/family cases then passed after adjusting the test's SVG floating-point
tolerance and adding the five-minute idle refresh. They verify actual SVG
coordinates, shared inspection, automatic updates, request deduplication,
preservation of an inspected point, failure/retry, frozen historical navigation,
resuming with **Nyt**, and a growing outage margin without invented points.

Live API checks preserved sample totals and extrema in the earlier audit range.
Every last plotted timestamp matches the corresponding current-reading
snapshot; the largest correction was **296 seconds**. A mobile browser first
replayed that earlier real current-reading snapshot, then used the real current
API on its next minute poll. All history queries used the deployed API. The
chart updated without reload, included all four latest readings, and had no
overflow or browser errors. This is a controlled browser replay, not an
additional physical bridge or elapsed-time reliability test.

See [dated latest-point evidence](evidence/chart-latest-20261004.json). A genuine
trailing margin still represents the time since the last received observation;
the web chart cannot show measurements the bridge has not uploaded yet.

## Upload timing and autumn clock change, 4 October 2026

The evening audit on firmware 0.4.3 inspected 125 windows per sensor during the
unattended boot. Collection boundaries stayed 300 seconds apart, but upload
receipts were a median 308 seconds apart. Window-to-receipt delay ranged from
4 to 307 seconds. The family API matched the database, server time agreed with
the checking computer, and the bridge reported no lost/quarantined records.
Waiting occupied about 17% of the audited intervals before browser polling.

Firmware 0.4.4 wakes the uploader when new durable records appear after a
successful drain. A 24-hour scheduling model at both 60- and 300-second cadences
checks that HTTP durations do not accumulate, while preserving retry,
authentication, Retry-After, startup and backlog deadlines. The full firmware
host suite passed. The exact ESP32-S3 build passed with ESP-IDF v5.5.2, retained
62% app-slot space, and its signature and retained catalog assets were verified.

All **71 application tests** passed, including repeated autumn-hour ingestion,
idempotent replay, separate hourly extrema, a 25-hour daily summary and correct
latest-reading order. Existing clock tests also cover the 23-hour spring day and
UTC continuity on the firmware. All **16 browser tests**, TypeScript/Svelte checks
and the web build passed. Both owner and family tests inspect the repeated
03:30 hour at phone width; the two timestamps show different UTC offsets and
retain their actual chart positions. A live family browser verified the deployed
offset labels, all four series and no overflow or browser errors.

The owner authorized OTA, and 0.4.4 was installed and confirmed at **23:49
Europe/Helsinki**. All four sensors supplied dated measurements from the new
boot, the ELF identity matched, and the bridge reported healthy storage/BLE/display,
zero loss/quarantine and no active alerts. Initial current-boot readings reached
the cloud 5–7 seconds after measurement. By 23:59, two full windows per sensor
had closed exactly 300 seconds apart and reached the cloud 7 and 5 seconds
after closing. The queue was empty and loss/quarantine remained zero.
Timings are recorded in [the dated evidence](evidence/upload-timing-20261004.json). Short post-update
observations do not establish long-term timing or physical DST acceptance.

## Physical recovery and unattended start

| Test                  | Observed result                                                                                                                                   |
| --------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------- |
| Task watchdog         | Suspended uploader caused reset reason 6; healthy monitoring/cloud returned in 66.9 seconds                                                       |
| Wi-Fi interruption    | Disconnected for 90 seconds; recovered in 93.2 seconds with the same boot, readings continuing, no reported loss                                  |
| OTA rollback          | Signed 0.4.2 candidate was restarted while pending; previous 0.4.1 booted and reported rollback                                                   |
| Successful OTA        | A new request validated 0.4.2; final 0.4.3 also validated with a current-boot dated measurement acknowledgement                                   |
| Final external supply | Owner removed battery and power-cycled; cloud confirmed a new power-on boot, four current-boot measurements, empty queue and zero loss/quarantine |

The external-supply test started the unattended run around **13:03 Europe/Helsinki on 4 October 2026**. At 13:05 all four readings were fresh and no alerts active. [Start evidence](evidence/unattended-start-20261004.json). The 48–72-hour continuous soak restarts at the 0.4.4 confirmation at 23:49 that evening. The soak and overall 1–3-month field run remain in progress, not passed.

USB provisioning/cloud enrollment, the on-screen Wi-Fi QR, Android association/DHCP and timeout, real BLE reception, readable Finnish values and KEY cycling have physical evidence. The original Android portal request reset exposed an IPv4-mapped IPv6 check defect; its host-tested correction still needs a physical browser retest. See [provisioning](provisioning.md).

## Storage horizon

The full retained five-sensor SQLite model includes all indexes, replay receipts, evaluation work, five-year hourly and ten-year daily summaries. Base sizes are 131,792,896 bytes at five minutes and 311,611,392 bytes at one minute. One bridge's 30-day health history adds 7,380,992 bytes, for totals of **139,173,888** and **318,992,384** bytes. Both pass the 350 MB planning ceiling; these are local storage measurements, not billable D1 usage or guaranteed remote timings.

[Normal profile](evidence/capacity-retained-five-sensors.json), [fast profile](evidence/capacity-retained-five-sensors-fast.json), [operations overhead](evidence/capacity-operations.json), [policy and reproduction](history-storage.md).

## Historical evidence

These retain the result at the time of the test. Older firmware versions, test counts and pending gates do not override current evidence above.

| Evidence                                                                                        | What it records                                                                                                     |
| ----------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------- |
| [Initial backend](evidence/m2-backend.json), [browser](evidence/m2-browser.json)                | Early end-to-end and authorization checks                                                                           |
| [Journal](evidence/m2-journal.json), [ACK](evidence/m2-ack-parser.json)                         | Durable-queue and parser models                                                                                     |
| [Early target build](evidence/firmware-build.json), [M2 build](evidence/firmware-build-m2.json) | Pinned toolchain and historical artifacts                                                                           |
| [First flash](evidence/s3-flash.json)                                                           | Startup memory/USB fixes and successful provisioning; superseded broken preview packages are not release candidates |
| [Cloud deployment](evidence/cloudflare-deployment.json)                                         | Initial account/schema/Access checks                                                                                |
| [Remote discovery](evidence/remote-discovery.json)                                              | Actual S3 scan requested without USB configuration                                                                  |
| [Family view](evidence/family-test.json)                                                        | Finnish display/KEY acceptance, sharing and 720-hour Access sessions                                                |
| [Retention release](evidence/retention-family-20261004.json)                                    | Summary backfill, preservation and family history/cleanup                                                           |

## Remaining physical and operational checks

Review the soak's health/history for unexplained boot changes, increasing loss, memory decline, stale sensors and undrained queues. Longer radio range/coexistence, enclosure self-heating, ADC calibration, current draw, RTC drift/backup, battery endurance/depletion recovery and actual flash-write power interruption need their own measurements. The observed cold start and short Wi-Fi interruption do not cover every power/network failure.

Hardware setup and future repeatable bench procedures are in [hardware](hardware.md) and [USB bench](s3-bench.md). The device is now unattended; fault injection and firmware deployment require an authorized maintenance task rather than routine documentation validation.
