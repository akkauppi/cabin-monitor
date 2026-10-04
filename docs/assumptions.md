# Assumptions and verified platform constraints

Implementation and D1/Workers limits reviewed 2026-10-04. A documentation finding is not a measured deployment result.
Hardware findings and source revisions are maintained in [hardware.md](hardware.md).

| Decision or fact                                                                                  | Basis                                                                                                                                           | Status / consequence                                                                                                                                                                                                            |
| ------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| One independent installation, four initial explicitly registered RuuviTags (1–5 supported)        | Owner brief                                                                                                                                     | `site_id` scopes data; no self-registration or SaaS billing                                                                                                                                                                     |
| Additional ESP32 BLE/Wi-Fi bridges upload directly to the same backend                            | Explicit owner update during implementation                                                                                                     | Individual credentials and one authoritative collector per tag; headless board selection/firmware and remote-reading downlink to RLCD remain planned                                                                            |
| External USB supply for the unattended run; battery removed for cold-start test                   | Owner brief                                                                                                                                     | One external-supply cold start passed; battery reinstallation unspecified; endurance/charging/depletion remain unmeasured                                                                                                       |
| Five-minute online persistence and uploads by default; one-minute profile remains supported       | Explicit owner update during implementation                                                                                                     | Lower historical resolution and up to five minutes of cloud evidence delay; passive acquisition/local updates remain independent. The administrator editor selects either profile; cloud configuration is cached on the gateway |
| UTC persistence, Europe/Helsinki display                                                          | Owner brief                                                                                                                                     | Browser timezone conversion must retain DST distinction                                                                                                                                                                         |
| Svelte SPA, three TypeScript Workers, one D1 database                                             | Owner brief and separate machine/human auth requirements                                                                                        | Adopted: device API, private dashboard, optional family view; no SSR, VM, MQTT or R2                                                                                                                                            |
| D1 Free: 500 MB/database and 5 GB/account; 50 queries/invocation; 100 bound parameters/query      | [D1 limits](https://developers.cloudflare.com/d1/platform/limits/)                                                                              | Documentation reviewed; shared-account headroom and remote latency pending                                                                                                                                                      |
| D1 Free: 5 million rows read/day and 100,000 rows written/day                                     | [D1 pricing](https://developers.cloudflare.com/d1/platform/pricing/)                                                                            | Tables, indexes, updates and deletion all consume resources; quota failures stop queries                                                                                                                                        |
| Workers Free: 100,000 requests/day and 10 ms CPU/request                                          | [Workers limits](https://developers.cloudflare.com/workers/platform/limits/)                                                                    | Waiting on I/O differs from CPU; actual CPU must be measured remotely                                                                                                                                                           |
| Private Static Assets require Worker authorization before serving                                 | [Static Assets billing](https://developers.cloudflare.com/workers/static-assets/billing-and-limitations/)                                       | `run_worker_first` invokes the Worker and consumes request quota; do not budget these as free asset-only requests                                                                                                               |
| Access can protect one entire Worker, including workers.dev, custom domains and previews          | [Access for Workers](https://developers.cloudflare.com/workers/configuration/cloudflare-access/)                                                | Protect dashboard only; machine origin must not receive human login challenges                                                                                                                                                  |
| Access JWT requires trusted signing keys, issuer and audience                                     | [JWT validation](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/validating-json/) | Verified server-side; an email header alone is not identity                                                                                                                                                                     |
| No retention guarantee before measured capacity and working compaction                            | Owner brief                                                                                                                                     | Measured complete five-sensor data sets fit below 350 MB; migration 0006 enforces bounded retention and owner cleanup                                                                                                           |
| Detailed five-minute observations for 30 days, hourly thereafter; hourly 5 years / daily 10 years | Explicit owner update during implementation; original aggregate horizons                                                                        | Active: 30-day detail (7 days at one minute), at least 5-year hourly / 10-year daily; previewed owner cleanup can shorten detail only                                                                                           |
| Multi-sensor charts implemented; floor plans remain deferred                                      | Delivery sequence                                                                                                                               | Shared Finnish comparison/history in owner and family views; no third-party chart package                                                                                                                                       |

Visible browser polling remains every 60 seconds. Following the owner’s report
of premature stale labels, web freshness includes upload/polling delay: fresh
through interval + 120 seconds, then waiting until max(300, 2 × interval + 60),
then stale. The server clock anchors age; the original measurement timestamp
is retained. The S3 local acquisition threshold remains five minutes.

The owner's initial installation now has four sensors, with a configurable
supported range of 1–5; increasing beyond five needs additional capacity and
hardware tests. Four sensors at five-minute resolution produce 1,152 sensor
rows/day, 34,560 rows/30 days, 103,680 rows/90 days and 420,480 rows/365 days.
The local demonstration deliberately uses five synthetic sensors to exercise the
current boundary, not as the real installation inventory.

For comparison, five sensors at one observation per five minutes produce 1,440 sensor rows/day,
43,200 rows/30 days, 129,600 rows/90 days, and 525,600 rows/365 days. One combined upload/five minutes
is 288 gateway requests/day. The supported one-minute profile produces 7,200
rows/day, 648,000 rows/90 days, 2,628,000 rows/365 days and 1,440 upload requests/day.
These are arithmetic, not billable-usage estimates.
Independent health heartbeats add about 1,440 requests/day per bridge and idle
discovery/control polling adds about 2,880 at a 30-second cadence, before retries.
Contact updates, current readings, durable work, indexes, authentication, browser
polling, retention and outage recovery add work. Account quotas may be shared.

Use `tools/capacity.py` for a reproducible local size and query-plan measurement.
SQLite file size is a planning proxy; it does not establish D1 cloud row accounting
or Worker CPU. A 30% unused storage margin is the initial review target, not an
automatic permission to increase intervals or discard data.

Cloud documentation is mutable. Recheck linked platform limits at deployment and
record the date, account plan, measured CPU/rows, expected backlog recovery and
remaining capacity in the deployment's private operations record. Current remote acceptance is recorded separately in [STATUS.md](../STATUS.md);
this platform review does not establish future quota headroom or unattended reliability.
