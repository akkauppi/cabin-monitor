# Gateway protocol v1

The executable schema is [`packages/contracts/index.ts`](../packages/contracts/index.ts), with the original synthetic [`ingest-v1.json`](../packages/contracts/fixtures/ingest-v1.json) fixture. [`openapi.yaml`](openapi.yaml) describes the wire format. No device endpoint accepts Cloudflare credentials. All device traffic uses certificate-validated HTTPS.

`POST /v1/ingest` accepts `Authorization: Bearer <individual gateway token>` and `Content-Type: application/json`. Generate at least 32 random bytes and base64url-encode them (43 characters); store the SHA-256 digest in D1. Tokens are deliberately random, so a password hash is unnecessary. The server derives site ownership from this registration and refuses a payload naming another gateway. Only pre-registered sensor identities may be persisted. The owner setup utility can register sensors explicitly; owner-created single-use enrollment and versioned configuration are described below.

Additional ESP32 BLE/Wi-Fi bridges use this same endpoint directly with their own gateway ID and independently revocable token. Every site/sensor identity has exactly one authoritative collector: `UNIQUE(site_id,external_id)` prevents assigning the same tag to two collectors, including disabled registrations. Ingestion checks both site and assigned gateway; a bridge cannot upload readings for a sensor owned by the RLCD gateway or another bridge. Multiple receivers must not independently contribute overlapping windows to a sensor's averages. This backend capability is tested; a generic bridge firmware target is not implemented.

An owner may explicitly reassign an existing sensor's `gateway_id` to a registered collector in the same site. The sensor's internal ID and history remain unchanged. Site and external sensor identity cannot be updated, and enabling a disabled sensor still enforces the site's active sensor limit. Stop/drain the old collector before reassignment: its subsequent queued records are rejected as `sensor_not_registered` and need operator handling. The browser can register, rename, reorder, enable/disable and configure assigned sensors. Moving an existing identity between collectors remains an explicit owner SQL operation; automatic failover and overlapping collectors are not implemented. Reapplying the same owner registration is idempotent even when the site is already at capacity; registering that identity against a different collector fails visibly.

Limits: 65,536 bytes enforced while streaming even without Content-Length; 20 records per envelope; five configured sensors per site; observation windows at most 300 seconds. UTC timestamps are integer Unix seconds. Intervals/uptime are integer monotonic milliseconds. Known wall times must be no earlier than 2020-01-01 or 90 days before receipt (whichever is later), and no more than 300 seconds ahead of receipt. The server's timestamp range accepts modest skew without describing it as good clock quality. Firmware must label its clock honestly. Configurable larger sensor limits are intentionally gated until capacity tests.

The owner-selected default cloud storage/upload profile is five minutes (300 seconds), with the one-minute profile retained as an explicit configuration choice. The five-minute profile has coarser history and slower cloud detection; local acquisition and display continue independently. The protocol accepts either profile without silently changing an observation's window.

IDs are 32 lowercase hexadecimal characters, assigned once at creation with a random boot prefix plus a non-repeating boot-local counter or a cryptographic 128-bit random identifier. Records keep their acquisition boot ID even when uploaded by a later boot. Sensor IDs are the 12 uppercase hexadecimal digits of RAWv2's sensor MAC. Sequence counters are metadata, never database keys. Unknown clock records retain null wall times and monotonic offsets; they are stored without updating time-ordered current state. A future time-anchor reconciliation protocol is not implemented in v1. Do not modify an already persisted record to reconstruct its time: immutable content would correctly conflict.

`last_packet_at` is packet reception time inside this window. `last_measurement_at` is reception of a newly progressing measurement, not a repeated advertisement, and must fall inside this window. `measurement_count` counts distinct progressions in this window; temperature/RH `count` counts only available values. Empty windows must have all latest fields null, no last-measurement timestamp, and zero counts. Null temperature/RH/pressure/battery require quality flags. Statistics use sums and counts for weighted aggregation, never averages of averages.

Quality flags (bit mask): 1 temperature unavailable; 2 RH unavailable; 4 pressure unavailable; 8 battery unavailable; 16 physically questionable reading; 32 coverage interrupted; 64 deduplication restart/ambiguity; 128 sequence unavailable; 256 TX power unavailable. Additional bits are reserved. Missing sequence/TX power are null even without those diagnostic bits. Pressure is pascals, battery millivolts, signal/transmit power dBm, temperature Celsius, humidity percent. Finite questionable measurements remain in the record; RH outside 0–100 needs bit 16. Other plausibility policy resides in the decoder and is not silently clamped by the API.

## Commit and retry semantics

Acceptance is **partial per record**, not atomic per HTTP request. Status 200 means all records acknowledged; 207 means inspect both arrays. Only remove immutable IDs explicitly present in `acknowledged`. An HTTP response alone is never an acknowledgement. A connection lost after commit must be retried unchanged. Error entries include `record_id` (null when no valid identifier exists), `code`, and `retryable`. Example:

```json
{
  "schema_version": 1,
  "acknowledged": ["0123456789abcdef0000000000000001"],
  "rejected": [],
  "server_time": 1790935261
}
```

`invalid_record`, `sensor_not_registered`, `record_conflict`, `expired_record`, and `future_record` require quarantine/operator attention. `storage_unavailable` and `quota_exhausted` preserve the queue and retry with exponential backoff and jitter. 401 means invalid/revoked token, 403 gateway identity mismatch, 400 invalid envelope/JSON, 413 oversized request, 415 incorrect content type. Whole-request database outages return 503 with `retryable:true`. Gateways must also honor 429/Retry-After from Cloudflare or an owner-configured rate limit. Enrollment has application throttling; ingestion still needs operator edge throttling if exposed to abuse.

The primary key `(gateway_id,record_id)` arbitrates concurrent retries. A database BEFORE INSERT trigger aborts reuse with a different SHA-256 of the canonical parsed record; JSON key order does not change the hash. Exact duplicates cause no insert, derived write, or new work. One D1 transactional batch per record contains its insert; AFTER INSERT triggers update current state and append durable alert-evaluation work in the same transaction. Failure in any trigger rolls back history too. The acknowledgement is appended only after D1 resolves successfully. Cloudflare documents [batch rollback semantics](https://developers.cloudflare.com/d1/worker-api/d1-database/#batch); tests use the actual local D1 runtime.

Current state advances strictly by `last_measurement_at`, with at least one valid temperature/RH sample; equal/older, empty, and unknown-time windows cannot refresh it. Gateway contact and cloud receipt use server time separately. A delayed cold window can add history and work but cannot overwrite a newer warm window. The current implementation stores durable evaluation work but does not run notification evaluation: a future consumer must additionally reject stale/backfilled work from live alert transitions. Do not imply these rows already deliver alerts.

At most 23 explicit D1 statements are issued for a full envelope (authentication, registry, contact, 20 record inserts), below the reviewed Free limit of 50 queries/invocation; trigger/index work still affects billed rows and CPU. Each insert has 15 bound parameters, below the documented 100. Deployment measurements remain required; these are bounds, not a free-tier guarantee. Migration 0006 enables bounded retention: 30-day detail (seven days at one-minute uploads), five-year hourly and ten-year daily summaries. Verified raw deletion atomically keeps an ID/hash receipt and removes its evaluation work; current readings remain pinned. Dated receipts outlive the 90-day replay horizon plus skew margin, so retries cannot repeat summary contributions after pruning. Undated diagnostics never contribute to summaries and have a bounded 90-day receipt/deduplication lifetime. See [retention policy](history-storage.md).

## Enrollment and configuration

Apply `0002_provisioning.sql` before using these endpoints. The owner prepares a new gateway registration, never public self-registration:

```sh
node tools/enrollment.mjs --site-id site-demo --gateway-id bridge-2
npx wrangler d1 execute cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json --file .local/enrollment-bridge-2/enrollment.sql
```

The first command only writes private local files with restrictive permissions. The second command is an explicit owner deployment action; review the SQL first and use `--local` for rehearsal. The site must already exist; gateway IDs must be new. The owner chooses the permitted site in SQL. Credential output never appears in logs. Read `enrollment-token` privately and enter it in the physical setup portal within 30 minutes (configurable 1–1440 minutes). SQL stores its SHA-256 digest, not its plaintext. Do not put that file in screenshots, examples or source control.

`POST /v1/enroll` has a 1024-byte JSON limit and the versioned [`enrollment-v1.json`](../packages/contracts/fixtures/enrollment-v1.json) shape. Before the first request, the device generates **an independent 32-byte random device token and 16-byte random redemption ID and persists both**, together with its pending enrollment credential. The request contains `schema_version:1`, `enrollment_token`, `device_token` and `redemption_id`. Neither gateway ID nor site ID is accepted from the device. Successful response is `{schema_version:1,gateway_id,configuration}` with no new credential to lose in transit. The device already has the bearer token durably stored.

One conditional SQL update claims an unexpired, unrevoked credential. A trigger installs the device-token hash in that same transaction. Concurrent devices cannot both claim the single-use credential. A retry with the identical saved token and redemption ID proves ownership and returns the same gateway/current configuration even if the original HTTP response was lost or the enrollment later expired. A different token or ID cannot reclaim it. The recovery proof stops working when the gateway is revoked, its token is rotated, or the enrollment is revoked. After success, the device may erase the enrollment secret and retains its own token and gateway ID. On response loss it retains all pending fields and retries unchanged; resetting the device before durable proof is saved would make recovery impossible, which is why persistence precedes the request.

Unknown, expired, revoked and claimed-by-other credentials return the same `401 enrollment_unavailable` without revealing whether the credential exists. Malformed payloads return 400; oversized bodies 413; wrong content type 415. Database/quota failures return 503 without exposing SQL or secrets. A D1-backed limiter allows ten attempts per minute in each of 256 slots selected by the first byte of SHA-256 of the trusted edge client IP. Its conditional upsert is atomic across concurrent requests, rejected attempts cannot grow the table, and it returns 429 with `Retry-After`. Colliding addresses intentionally share the quota; missing IPs use one shared slot. This small-installation limit bounds limiter storage (256 rows) rather than promising protection against distributed quota exhaustion. Edge rate limiting remains advisable for a publicly reachable enrollment route.

`GET /v1/config`, authenticated with the gateway token, returns the complete [`configuration-v1.json`](../packages/contracts/fixtures/configuration-v1.json) shape. `?version=N` returns bodyless 304 when N is still current; other versions return the complete current configuration. The response and version are read in one SQL snapshot. Configuration/contact reads do not update sensor freshness. Successful authenticated polling records gateway contact independently. Unknown/revoked credentials return 401, invalid server configuration returns `503 configuration_invalid`, and clients keep the last validated cache on either network or backend failure.

The cloud is the sole authority after enrollment. Cache a validated complete configuration atomically before applying it. Verify site/gateway identity and monotonically increasing versions; never overwrite a newer local cache with a late older response. Sensors include a stable ID, printable ASCII plus ÄÖÅäöå name (1–24 characters, up to 48 UTF-8 bytes for the RLCD font), ordering and nullable local warning thresholds. Null means disabled. Supported measurement/upload interval pairs are `(60,60)` and `(300,300)` seconds; the default is `(300,300)`, and mismatched pairs are rejected. A zero-sensor configuration is valid during enrollment and must display an unconfigured state without registering nearby advertisements. The backend enforces at most five active sensors across the site, including multiple bridges.

The human Worker exposes administrator-only `GET /api/gateways/:id/configuration` and same-origin administrator `PATCH` on that path. The dashboard configuration form uses these endpoints; viewers cannot read or mutate this configuration. Owner configuration changes use `updateGatewayConfiguration` behind the administrator/CSRF boundary. The input includes `expected_version`; mismatched or concurrent stale submissions return `409 configuration_version_conflict`. A random revision guard in one D1 batch makes every registry change conditional on winning the version update. A failure in any registration rolls the whole batch back. Existing histories retain their sensor identity. Database triggers also increment gateway configuration versions for direct owner SQL changes to sensor names, assignments, ordering, enablement, thresholds and profiles. Version numbers may skip; only increasing order is meaningful. Cross-site access and duplicate collector assignments remain rejected. Disabling/removing an assignment leaves old history intact and causes later collector uploads to require explicit quarantine handling.

Revocation is an owner operation: set `gateways.revoked_at` to UTC Unix seconds; it immediately rejects ingestion, configuration, discovery, health, firmware downloads and enrollment recovery. Rotate by replacing only that gateway's `token_hash` with the hash of a new 32-byte random token and securely installing the new token on the device. Never reuse the enrollment credential as the device token. An authenticated over-the-air rotation workflow is not implemented; manual credential replacement is the current recovery path. Gateway credentials do not authorize human APIs.

## Remote tag discovery

Apply `0003_discovery.sql` before deploying this feature. An administrator uses
`GET /api/gateways/:id/discovery` to read the current preview, `POST` to start a
new scan and `DELETE` to cancel it. All three enforce site ownership; mutations
also require the ordinary same-origin/`X-Cabin-Request: 1` checks. Viewers cannot
access candidate tags. The response includes a nullable `request_id`, status
(`idle`, `waiting`, `scanning` or `complete`), nullable Unix `expires_at` and
`reported_at`, and `candidates`.

The enrolled gateway posts to `POST /v1/discovery` with its individual bearer
token and JSON limited to 8,192 bytes. An idle poll sends:

```json
{
  "schema_version": 1,
  "request_id": null,
  "finished": false,
  "candidates": []
}
```

The response has `schema_version: 1`, the current `configuration_version`, and
`discovery`, either null or `{ "request_id": "<32 lowercase hex>", "seconds": 60 }`.
Duration is shortened to the remaining preview lifetime when under 60 seconds.
The device starts a timer once per request ID; repeated responses never extend
the scan. Reports echo that ID, include `finished`, and contain at most 16
distinct candidates. Each has a 12-uppercase-hex `sensor_id`, nullable
`temperature_c` (-200–200), nullable `humidity_pct` (0–100), integer `rssi_dbm`
(-127–20) and integer `last_packet_age_ms` (0–300,000). Schema validation rejects
extra fields, duplicate identities and nonempty idle reports. See the executable
[discovery schemas](../packages/contracts/discovery.ts).

There is at most one preview per gateway. Requests expire five minutes after
creation; expired results are hidden immediately and deleted on subsequent
access or by the five-minute cleanup schedule. Stale request IDs cannot replace
a newer scan, and a completed scan cannot be rewritten. Candidate previews
never create sensor assignments, observations or evaluation work. Registration
occurs only when the administrator selects tags and saves the configuration.
An independent physical USB scan is never included in cloud candidate reports.

The device polls every 30 seconds while idle and every five seconds during a
scan; the open browser picker refreshes every two seconds while waiting or
scanning. Failures use a separate bounded backoff, with authentication errors
delayed ten minutes and HTTP Retry-After honored. A higher configuration version
prompts an early fetch of `/v1/config`, so saving selected tags need not wait for
the next five-minute observation upload. These extra control requests and D1
reads must be included in deployment cost measurements.

## Human boundary

The authenticated dashboard also offers `GET /api/history?sensor=<internal ID>&from=<Unix seconds>&to=<Unix seconds>`.
The range must be positive, at most 366 days, no earlier than 2020 and no more
than five minutes into the future. The sensor must be enabled and belong to the
verified site. Results use five-minute/half-hour detail, stored hourly summaries
(up to 31 days) or stored site-calendar daily summaries (longer ranges). Means
use sums/counts and extrema retain original observed minima/maxima. Unknown-time
observations are excluded, and absent buckets remain gaps. Stored summary
requests expand to whole bucket boundaries and return those actual `from`/`to`
values. Each point includes `until`, including 23/25-hour local days; daily
`bucket_seconds=86400` is nominal. See `packages/contracts/history.ts` and
[summary storage](history-storage.md).

`GET /api/current` includes `server_time` and each sensor’s `interval_seconds`
so web freshness reflects upload cadence without trusting the browser clock.

`GET /api/family` and same-origin administrator `PATCH {"enabled":boolean}`
control the optional separate family Worker, with migration `0004_family_view.sql`.
This Worker intentionally serves public read-only measurements/history only when
the site switch is enabled. It validates its exact hostname and the switch for
every request, including assets. It implements no configuration/discovery/ingest
routes and rejects mutations. The authenticated Worker below keeps its existing
Access boundary. See [family test guide](family-test.md).

The dashboard uses a separate Worker. `authenticateHuman` verifies RS256 JWT signatures against JWKS discovered only from the configured Cloudflare Access team hostname, checks issuer, audience, expiry and required claims, then resolves a site-specific database role from the verified email. Unverified email headers have no effect. An exact configured hostname check fails alternate/preview hosts closed. Mutations require admin role, exact Origin and `X-Cabin-Request: 1`; use same-origin requests. There is no production local-auth switch. The local harness uses test signing keys and a simulated trusted JWKS response in its runtime, never a deployed bypass.

Reviewed 2026-10-02: [D1 limits](https://developers.cloudflare.com/d1/platform/limits/), [Access JWT validation](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/validating-json/).

## Firmware transport scheduling

The journal actor persists an immutable binary record before exposing it to the
uploader. A batch contains at most ten records: newest pending nonempty windows
for registered sensors first, followed by oldest history. Empty windows still
drain as history and never replace a fresh sample. On reconnect, acquisition
closes a partial window before backlog selection when it spans at least 60 seconds;
otherwise the recently completed window is already the fresh snapshot; a timed-out closure postpones
that backlog attempt. These recovery/configuration windows may be shorter than
the selected profile, without overlapping statistics or changing its normal
60/300-second interval. Repeated failed attempts request at most one additional
partial window per minute.

Successful batches with remaining history drain every two seconds. In firmware
0.4.4, a successfully drained uploader wakes when the journal has new durable
records, so request duration cannot accumulate as drift behind collection.
The chosen upload interval remains the idle fallback. Failure/authentication
backoff, startup acknowledgement waits and `Retry-After` cannot be shortened by
new records. Independent health reports
are sent every 60 seconds. Until a dated current-boot measurement is acknowledged,
successful ingestion retries use at most a 30-second delay. Periodic configuration
uses an authenticated conditional GET on the first upload after its interval
expires, including HTTP 304 contact updates. The independent discovery/control
poll can trigger an earlier fetch when the configuration version changes,
so budget those requests and reads, plus the discovery/control polls described
above, in addition to observation ingestion. Storage
selection, acknowledgements and permanent-rejection quarantine run in the flash
actor; the network task never owns the flash journal. See [journal](journal.md)
for capacity, overflow, corruption handling and volatile exposure.

## Health and firmware updates

`POST /v1/health` accepts the strict [health fixture](../packages/contracts/fixtures/health-v1.json) shape, bounded to 4,096 bytes and authenticated with the assigned gateway token. Server receipt time tracks contact; it never substitutes for a sensor measurement timestamp. The response contains a nullable owner-authorized firmware manifest. `GET /v1/firmware/:sha256` serves only the requesting gateway’s active, unexpired assigned release. Static assets cannot bypass the Worker.

Owner-only `GET /api/operations` reports health, outage/recovery events, update state and releases. `PATCH` changes the bridge/sensor timeout settings. `POST /api/gateways/:id/update` requires `{sha256, confirm: true}`; `DELETE` can cancel a queued command before delivery. Both use Access administrator, site and same-origin checks. Family routes expose none of these operations. See [unattended operation](unattended-test.md) for signature validation, attempt persistence, rollback and diagnostic retention.
