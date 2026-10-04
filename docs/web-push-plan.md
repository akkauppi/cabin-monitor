# Web Push alert plan

**Status: design proposal, 5 October 2026. Not implemented or enabled.** The owner
selected Web Push and requested a documented plan before implementation. This
document authorizes no deployment, database migration, notification, key creation
or bridge update. All defaults below are proposals, not live settings.

The intended result is dependable, quiet Android notifications: an alert opens
only after sufficient new measurements support it, remains active through small
fluctuations, and clears only after sustained recovery. Missing data is a separate
condition, never evidence that the temperature is safe. Family members opt in once
on their own phones; receiving notifications does not depend on an owner login
session, an open browser tab or a computer at the cabin.

## Scope and current foundations

Version one covers low/high temperature, high relative humidity, bridge offline,
missing sensor measurements and bridge health problems. It supports the existing
five-sensor limit, one bridge and up to ten enrolled browsers per installation.
One device may subscribe to selected sensors and alert categories. An owner sets
the rules; a recipient controls only their own notifications.

The first supported phone/browser combination is Android with current stable
Chrome. Test both a normal browser shortcut and the installed web app. Desktop
and other browsers may be enabled only after their permission, background delivery
and renewal paths pass equivalent checks. Multiple severity tiers, automatic
heating control, SMS/email fallbacks and native applications are outside version
one. This remains supplementary monitoring; Web Push cannot guarantee an alarm
will wake a person or override Android notification settings.

Relevant existing code and constraints:

| Foundation                                                                                                      | Consequence for implementation                                                                                                             |
| --------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| [Immutable ingestion](../packages/backend/ingest.ts) and [observation contract](../packages/contracts/index.ts) | Evaluate actual new measurements; delivery failures must never change ingestion acknowledgements.                                          |
| [Initial migration](../migrations/0001_initial.sql)                                                             | `evaluation_work` is already inserted transactionally with observations, but has no consumer and contains historical pending work.         |
| [Operations monitoring](../packages/backend/operations.ts)                                                      | Bridge/sensor health transitions exist; the current scheduled check runs every five minutes and has no external delivery.                  |
| [Freshness rules](../apps/dashboard/src/freshness.ts)                                                           | Measurement age is distinct from bridge contact and upload receipt.                                                                        |
| [Family Worker](../apps/family/worker/index.ts) and [security headers](../apps/dashboard/worker/security.ts)    | Family access currently permits only GET/HEAD and is owner-controlled. Enrollment requires a deliberately separate authorization boundary. |
| [Time model](time.md), [retention](history-storage.md) and [architecture](architecture.md)                      | Preserve UTC/provenance, historical extrema, five-year hourly and ten-year daily retention.                                                |

No firmware changes are needed. In particular, cloud rules are separate from the
existing device display warning thresholds: creating or editing a push rule must
not change bridge configuration, upload frequency or firmware.

## Alert rules and proposed defaults

Rules start disabled. The owner chooses which indoor sensors need protection and
their thresholds; an outdoor sensor does not acquire a frost alert automatically.
The numbers in this table illustrate behavior and are not a recommendation for a
particular building or thermostat setting.

| Setting                 | Proposed behavior                                                                                                                        |
| ----------------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| Low-temperature example | Trigger at **5 °C or below**; clear at **7 °C or above**.                                                                                |
| High-temperature rule   | Trigger at or above the chosen limit; clear at or below a separately displayed lower limit. Initial hysteresis suggestion: 2 °C.         |
| High-humidity rule      | Trigger at or above the chosen limit; clear below it by a configurable margin. Initial suggestion: 5 **percentage points**.              |
| Trigger persistence     | 15 minutes of qualifying fresh measurement evidence.                                                                                     |
| Recovery persistence    | 10 minutes of qualifying fresh measurement evidence.                                                                                     |
| Bridge missing          | Preserve the configured threshold, currently 15 minutes without contact.                                                                 |
| Sensor missing          | Preserve the configured threshold, currently 20 minutes without a new measurement.                                                       |
| Routine delivery        | One opening message, one recovery message, and an optional reminder every four hours while still active and supported by fresh evidence. |
| Quiet hours             | Off initially; configurable per recipient in Europe/Helsinki.                                                                            |
| Snooze                  | Per recipient, with an explicit end time; offer one hour, eight hours or a chosen time.                                                  |

The editor displays trigger and recovery values together, including units. For a
low rule, recovery must be strictly above the trigger; for a high rule it must be
strictly below it. Humidity limits stay within 0–100%. Validate finite values,
positive hysteresis and bounded durations on the server. Offer persistence from
one collection interval through six hours; warn in the editor that five-minute
collection cannot provide immediate detection. Changing the collection profile
does not silently shorten a rule's configured duration.

### State transitions

Keep the condition state separate from data availability and delivery state:

```mermaid
stateDiagram-v2
  [*] --> Normal
  Normal --> Pending: Trigger evidence starts
  Pending --> Normal: Evidence breaks
  Pending --> Active: Trigger persistence satisfied
  Active --> Recovering: Recovery evidence starts
  Recovering --> Active: Recovery evidence breaks
  Recovering --> Normal: Recovery persistence satisfied
```

For the low-temperature example, the 5–7 °C band retains an already active alarm.
Before activation, a reading above 5 °C cancels the pending trigger. During
recovery, a reading below 7 °C cancels the recovery timer. Equality qualifies at
both limits. High rules reverse these comparisons. Each opening creates one
incident; reminders belong to that incident instead of creating more incidents.

If measurements become unavailable, reset pending trigger/recovery evidence and
mark availability **unknown**. An active incident remains active with unknown
current conditions; it cannot generate a recovery message. A normal rule with
unknown data is not displayed as verified normal. Once fresh evidence returns,
start any required persistence again. Acknowledging an incident affects reminders
for that recipient only; it never changes the measured condition.

Editing a rule creates a new rule version and starts fresh evidence collection.
Disabling a rule or removing a sensor closes its incident as **monitoring stopped**,
not **recovered**, and cancels unsent messages. Preserve that distinction in history.

### What counts as sustained evidence

Use each observation's last actual measurement time and metric values, not its
cloud receipt time, chart bucket label or the time of an evaluation tick.

1. Require a registered, enabled sensor, a dated nonempty observation, a valid
   metric and a last measurement no more than `collection interval + 120 seconds`
   old at evaluation. This is 420 seconds at the normal profile and 180 seconds at
   one minute. More than five seconds in the future is ineligible. These are
   deliberately stricter requirements than admission into historical storage.
2. Accept consistent `synchronized` or `rtc` clock provenance. For version one,
   retain `unknown` and `reconstructed` records in history but exclude them from
   trigger and recovery evidence. A known clock fault also makes evidence
   ineligible. RTC provenance does not establish measured long-term clock accuracy.
3. Advance only on a strictly newer actual measurement. Duplicate records,
   equal timestamps, repeated BLE advertisements and older backfill do not
   advance timers. Process available work deterministically by sensor and
   measurement time; never roll a rule backwards when older data arrives later.
   Ignored older records cannot invalidate newer fresh evidence either.
4. Require the latest value to meet the boundary. Also check the observation's
   extrema: a low trigger requires its maximum to be at or below the trigger;
   low recovery requires its minimum to be at or above the recovery boundary.
   Reverse this for high rules. A window containing contrary evidence resets
   that pending streak. This avoids treating one brief minimum as sustained cold.
5. A streak starts at the last measurement time of its first qualifying window,
   with zero elapsed credit. Require at least two distinct qualifying windows
   and the configured elapsed duration between actual measurement times. A gap
   greater than `interval + 120 seconds` breaks the streak. Partial windows do
   not count as whole collection intervals.
6. Reset a streak across a boot, a clock-quality change, overlapping collection
   windows, or a UTC-window progression inconsistent with monotonic progression
   by more than five seconds. Keep an active incident latched across those
   changes. Do not use wall-clock jumps to complete persistence.
7. Interpret [quality bits](../firmware/components/cabin_core/include/cabin_core.h)
   explicitly. Missing relevant metrics, suspect values, missing measurement
   sequence or ambiguous sequence make the window ineligible. Missing battery
   or pressure does not invalidate a valid temperature. `COVERAGE_LOSS` (32)
   indicates sequence gaps and must not blanket-disable all alerts; retain that
   diagnostic and enforce the timestamp/gap checks above.

There are no per-sample timestamps or maximum inter-sample gaps in the current
contract. This policy establishes persistence in successive observed windows,
not proof that the physical temperature was continuously below a limit between
every sample. Do not describe it as such in the UI.

Example: qualifying last measurements at 12:00, 12:05, 12:10 and 12:15 satisfy a
15-minute trigger at the fourth observation. Polling the 12:00 record for fifteen
minutes does not. Recovery measurements at 12:20, 12:25 and 12:30, each with all
observed temperatures at least 7 °C, clear the incident at 12:30. A missing 12:25
window breaks that recovery streak.

With timely uploads and five-minute collection, the example may take roughly
20 minutes from a physical crossing to satisfy the rule, plus scheduling and push
delivery time. An aggregate window straddling the boundary can add another
interval. Neither the one-minute evaluator nor browser polling increases sensor
sampling resolution.

### Outages and related alerts

The notification evaluator reads current gateway contact, health and latest
measurement records directly. Reuse the existing configurable missing thresholds
and condition predicates; do not parse translated alert text as a machine API.
The existing owner health log remains a contact/health log. Add a distinct view of
notification incidents so its instantaneous status is not confused with the
notification engine's recovery confirmation.

- Open bridge/sensor missing incidents when age exceeds the configured threshold. A
  newly enabled monitor gets a full threshold of observation time before declaring
  a never-seen device missing; enabling notifications does not replay old outages.
- Track the last eligible measurement separately for each monitored metric.
  A future timestamp or valid humidity beside an invalid temperature must not
  conceal missing temperature evidence. Group prolonged metric unavailability
  into one sensor incident, with the affected measurements in its details.
- Confirm bridge recovery with two distinct post-outage contacts at least sixty
  seconds apart. Confirm sensor recovery with two fresh observations at least one
  configured collection interval apart. One reconnect packet does not clear all
  sensor incidents.
- For other bridge health problems, require two distinct unhealthy health reports
  at least sixty seconds apart; require two healthy reports for recovery. Old health
  reports cannot advance either timer.
- A bridge outage suppresses new child sensor-missing notifications. Preserve
  already open incidents and stop their reminders while the parent outage explains
  the missing data. After bridge recovery, allow a sensor its configured missing
  threshold to produce fresh data before notifying about it separately.
- Temperature recovery still requires its own measurement evidence. An online
  bridge or a recovered network does not imply a warm room. A health snapshot with
  several faults produces one bridge-health incident, with changed causes in its
  details, rather than one phone message per failed component.

## Cloud architecture and durable processing

Add a notification Worker with a one-minute scheduled invocation and D1 access.
Keep it separate from gateway ingestion and the existing five-minute maintenance
job, so push-provider latency and retries cannot delay device acknowledgements or
retention. Start with D1 as the durable work queue; no VM, MQTT broker or additional
queue service is required by this design.

```mermaid
flowchart LR
  Ingest[Existing ingestion] --> DB[(D1 observations and evaluation work)]
  Health[Existing contact and health records] --> DB
  DB --> Evaluate[Notification evaluator]
  Evaluate --> Atomic[Atomic state, incident and outbox update]
  Atomic --> DB
  DB --> Send[Bounded delivery attempts]
  Send --> Provider[Browser push service]
  Provider --> SW[Phone notification service worker]
  SW --> Phone[Visible Finnish notification]
```

The schema needs versioned rules, current evaluator state, incidents/events,
recipient grants, encrypted subscriptions, delivery jobs/attempts and evaluator
progress/leases. Add new migrations after 0007; do not rewrite deployed migrations.
Events retain the rule version, thresholds, evidence record IDs, measurement
times and reason. Keep a small evidence snapshot independent of raw-observation
retention; an alert must not disappear when its original detail window is cleaned.

The processing contract is:

1. Persist an activation time per rule version. Require fresh evidence measured
   after activation, so historical `evaluation_work` rows are not a new-alert
   backlog. Do not rewrite all historical pending rows in a deployment request.
2. Consume recent pending work using a new index on state and creation time;
   filter by site and the applicable freshness/activation limits. Mark consumed
   rows done in the state transaction, matching their immutable gateway/record
   identity as well as pending state. Do not use an ever-increasing work-ID cursor:
   [SQLite can reuse its integer primary keys](https://www.sqlite.org/autoinc.html)
   after deletion. Retire expired
   pending work in bounded batches, without making fresh work wait behind it.
   If evaluator downtime or cleanup creates an evidence gap, reset persistence
   and resume from current data. Never pin raw history indefinitely to rescue an
   alert backlog.
3. Serialize each site's evaluation with an expiring lease and fencing revision.
   Commit consumed-work progress, condition revision, incident transition and unique
   delivery intent in one guarded D1 transaction. Every guarded write must fail
   or have no effect if the lease/revision changed. A crash cannot leave an
   incident committed without its delivery intent, or acknowledge uncommitted work.
4. A delivery worker leases due jobs, then performs network calls outside the
   transaction. Enforce uniqueness for each logical event/recipient pair.
   Persist an attempt before sending and recover expired leases after a crash.
5. Recheck the global switch, rule version, recipient grant, availability and
   current incident revision immediately before sending. Coalesce unsent updates
   to the newest state per rule/recipient. Recovery supersedes a queued opening.
   If an opening was never attempted, avoid an isolated recovery notification;
   an uncertain network result counts as possibly delivered.

Use per-rule increasing revisions and stable incident/event IDs. Nonexpired jobs
use **at-least-once processing**: a timeout after provider acceptance cannot prove
whether the message was accepted, so a retry may send it again. Notification
replacement and device-side revision checks limit duplicates. Expiry or permanent
failure can still prevent delivery; never promise exactly-once phone delivery.

## Delivery policy

Store delivery outcomes separately from incident state. In particular, **accepted
by push service**, **display reported by browser** and **acknowledged by person**
are different facts. A missing browser receipt is not proof of failure, and API
success is not proof that a person saw the message.

| Situation                                           | Planned handling                                                                                                                           |
| --------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| Successful provider response                        | Mark accepted; stop transport retries for that event.                                                                                      |
| Network failure or 5xx                              | Retry after approximately 1, 2, 5, 15 and 30 minutes, with jitter; stop when superseded or expired.                                        |
| 429                                                 | Honor `Retry-After`; do not retry past the job's expiry.                                                                                   |
| Expired/invalid endpoint (provider-defined 404/410) | Disable that subscription and cancel its jobs; show re-enrollment needed to the owner and on that browser's next visit.                    |
| 400, 401 or 403                                     | Record a configuration/payload failure; pause repeated failing sends and show an owner diagnostic. Do not retry every minute indefinitely. |
| Phone offline                                       | Let the provider retain a message only for its TTL. Do not replay every missed transition on reconnect.                                    |
| Rule still active later                             | Create a new reminder only at its configured interval and only with fresh supporting evidence.                                             |

An opening/reminder expires fifteen minutes after its delivery intent; a recovery
expires after one hour. Set provider TTL to the **remaining** lifetime, not a fresh
lifetime on each retry. An outage reminder is supported by a fresh evaluation of
contact absence; a temperature reminder needs fresh measurements. Quiet hours and
snooze retain incident state but no sequence of delayed notifications. On release,
send at most the current applicable update, with fresh evidence and a new lifetime.

Use an opaque per-rule/per-recipient topic for queued replacement, and a stable
notification tag for visible replacement. Topics must contain no site names,
hardware IDs or other identifying metadata. TTL, urgency and replacement are
defined in [RFC 8030](https://www.rfc-editor.org/rfc/rfc8030.html#section-5).
Request high delivery urgency for openings, normal for reminders/recoveries;
this is not permission to bypass Android Do Not Disturb.

The service worker stores the newest revision per rule and validates payload
version, age and click destination. Duplicate delivery refreshes the same visible
notification without repeated sound. An older revision must never replace a
newer recovery with an obsolete alarm. Where a visible notification is required
but current state cannot be established, show a dated update or a neutral prompt
to check the current situation, not a claim that an old alarm is current. Exercise
this behavior on actual Android devices; do not depend on silent background push.
Complete push handling with `event.waitUntil()` and display independently of an
optional receipt request. See [service-worker push handling](https://web.dev/articles/push-notifications-handling-messages).

A recipient acknowledging an incident stops that incident's reminders on that
device. Recovery still arrives if an opening may have arrived. A new incident
after genuine recovery is eligible immediately; there is no global cooldown that
would conceal a second event. Snooze and quiet hours are explicit recipient
choices, not changes to monitoring. During quiet hours, an incident that both
opens and closes without any send produces history only.

Store durations in seconds and activation times, deadlines and leases in UTC.
Evaluate quiet hours as a local-time predicate in Europe/Helsinki: repeated autumn
hours remain quiet when
inside the chosen interval; a skipped spring boundary takes effect at the first
existing time outside it. Release a deferred update once, not once per local-hour
label. Record the applicable offset in diagnostic timestamps.

## Enrollment, privacy and the public link

Use the family origin for the notification service worker, with a dedicated
`/notify/` scope. It must not depend on Cloudflare Access cookies. The owner can
also enroll their own phone through this flow. Browser permission and server-side
recipient authorization are separate requirements.

1. An authenticated owner creates a recipient invitation, selecting sensors and
   alert categories. Present a shareable link and QR code, with no manual sensor
   IDs, application keys or authentication codes. Invitations are single-use,
   expire after 24 hours and have at least 128 bits of random entropy.
2. Put the invitation secret in the URL fragment, remove it from visible history
   immediately after reading it, and redeem it in a bounded POST body. Store only
   its hash. Prevent reuse and concurrent double redemption atomically.
3. On that phone, **Ota ilmoitukset käyttöön** requests browser permission in a
   user gesture and registers the subscription. Enrollment grants only that
   device's subscription/preferences, incident summaries and acknowledgement
   endpoints. It grants no settings, history, discovery or firmware access.
4. Keep the server grant valid until the owner revokes it; it has no short owner
   session expiry. A Secure, HttpOnly, same-site device-management cookie is
   renewed on visits, with a proposed one-year lifetime. Browser storage policies
   may still remove it. Losing it requires re-enrollment to manage the device,
   not anonymous recovery of a grant. Delivery itself does not require that cookie.
5. Offer **Lähetä testi** and an explicit confirmation that the phone showed it.
   A new recipient sees current active conditions once, when still supported by
   fresh evidence, rather than receiving the site's incident history.

**The public viewing switch and invitation-based notifications remain separate.**
Turning off the public page removes anonymous viewing, but does not revoke a
deliberately invited recipient. The owner gets a distinct global notification
switch and individual device revocation; either cancels affected unsent jobs.
Both controls must explain this distinction beside the switch.

This requires a narrow, explicit exception to today's family Worker's blanket
GET/HEAD and public-view gating: `/notify/` serves a generic enrollment shell and
its service worker, while its private APIs require a valid invitation or device
grant. The shell contains no site data. All existing family pages, assets and
reading APIs retain their current public-view checks. If public viewing is off,
tapping a push opens a grant-protected incident summary under `/notify/`, not an
authentication bypass to the ordinary dashboard. Document and test this new
boundary, including the corresponding repository security instructions, before
shipping it.

Security requirements for that boundary:

- Owner mutations retain Access JWT, site-admin authorization, exact Origin and
  `X-Cabin-Request: 1`. Device mutations require their scoped grant, exact Origin,
  the same header, JSON size limits and per-grant rate limits. No permissive CORS.
  Initially limit subscription bodies to 8 KiB, management requests to 30/minute
  per grant, and test sends to one/minute and five/day per device. Allow at most
  twenty unredeemed invitations per site, separate from its ten-device limit.
- Validate subscription key lengths and encoding. Accept only HTTPS push
  endpoints on an explicit provider allowlist verified during implementation;
  forbid credentials, IP literals, unexpected ports and redirects. Never turn
  endpoint enrollment into arbitrary server-side fetching.
- Encrypt stored subscription endpoints and authentication material with a
  Worker-held key; keep a separate hash for deduplication. Store VAPID private
  material and encryption keys only as secrets. Do not reuse device tokens or
  OTA signing keys, and exclude secrets/endpoints from logs and public evidence.
- Use a maintained Worker-compatible Web Push implementation with test vectors,
  [RFC 8291 payload encryption](https://www.rfc-editor.org/rfc/rfc8291.html) and
  [RFC 8292 VAPID](https://www.rfc-editor.org/rfc/rfc8292.html). Benchmark it before
  selecting a dependency. Keep VAPID key versions; key replacement requires an
  enrollment migration, not silently discarding all existing subscriptions.
- Default lock-screen content uses the generic application name, family-visible
  sensor label, metric, measurement time and alert state. Omit private site names,
  location, hardware identity and owner URLs. Offer a less detailed preview.
- Add only the service-worker CSP permission needed for same-origin registration.
  Do not cache dashboards, authenticated APIs, invitation responses or readings
  in the service worker. Use same-origin validated notification click destinations.
- Check revocation again before every send. Already accepted or displayed push
  content cannot reliably be recalled; keep payloads minimal and lifetimes short.

On each visit, reconcile permission, `getSubscription()` and server enrollment.
Use permission-change/subscription-change events as additional signals, not the
only renewal mechanism: [`pushsubscriptionchange` has limited support](https://developer.mozilla.org/en-US/docs/Web/API/ServiceWorkerGlobalScope/pushsubscriptionchange_event).
Chrome's Android permission prompt may return `default` on timeout and allow a
later decision through Site Controls; do not mark that as permanent denial or
loop the prompt. See [Chrome's permission guidance](https://developer.chrome.com/blog/notification-prompts-android).
Unsubscribe removes the local subscription and revokes its server grant; owner
revocation works even when that phone is offline. Do not declare a quiet phone
invalid merely because it has not opened the dashboard recently.

## Finnish interface

Keep the family landing view compact. Put enrollment, test, pause, recipient
preferences and help under **Valikko → Ilmoitukset**. An active incident may add
one concise, tappable warning near its sensor; explanations and delivery details
belong behind that action. Preserve black/white/grey, one accent, square corners
and accessible status text rather than color alone.

Examples of notification wording:

- **Lämpötila alhainen · Keittiö** — “4,8 °C · mitattu 12.15. Alaraja 5 °C.”
- **Lämpötila palautunut · Keittiö** — “7,2 °C · mitattu 12.30.”
- **Mittaukset puuttuvat** — “Uusia mittauksia ei ole saatu 20 minuuttiin.”

Details show the duration requirement, trigger/recovery boundaries, evidence
times, current freshness and incident history. Use **Hälytys aktiivinen — ei tuoretta
mittausta** when cold was detected before an outage, rather than implying recovery.
The owner view includes rule enable/disable, invited devices, last evaluator run,
delivery failures and **Ilmoitusten toimituksessa häiriö**. Distinguish **Lähetys
hyväksytty**, **Näyttö vahvistettu** and **Kuitattu**; never label provider acceptance
as “seen”.

## Capacity, observability and operating limits

Plan for five sensors, up to 32 enabled rules including health conditions, and ten
subscriptions. Bound work per invocation by measured CPU, query and subrequest
cost. A one-minute schedule means 1,440 invocations/day, not a guarantee that each
tick occurs precisely on time. Target evaluation within two minutes of eligible
data becoming available, and provider acceptance within another two minutes when
the provider is healthy. Measure both; handset display has no guaranteed deadline.

Proposed storage bounds per installation:

| Data                                             | Bound/retention                                                                                                |
| ------------------------------------------------ | -------------------------------------------------------------------------------------------------------------- |
| Rule and recipient state                         | 32 rules, ten subscriptions; one current state per rule.                                                       |
| Unsent delivery jobs                             | At most one pending current update per rule/recipient; cap 500 including tests and recovery of in-flight work. |
| Closed incidents/events                          | 90 days, at most 2,000 events; retain open incidents regardless of age.                                        |
| Delivery attempts                                | 30 days, at most 10,000 compact records; no endpoint, credential or full encrypted payload in attempt logs.    |
| Expired invitations/revoked subscription secrets | Delete within seven days; preserve only non-secret audit facts where needed.                                   |

For a long-running open incident, retain its header, opening evidence and latest
state; prune older reminder/attempt detail under the same caps. An unresolved
incident must not retain an unlimited series of reminder events.

Set an initial incremental storage budget of 10 MB, including indexes, and verify
it with the existing capacity model. The current one-minute five-sensor model is
319.0 MB; the combined model must remain below the existing 350 MB planning
ceiling within the 500 MB Free database. Do not trade away long-term temperature
summaries for delivery logs. Never silently drop an active incident to satisfy a
queue bound: coalesce delivery jobs and expose an overload diagnostic.

Measure query rows read/written, not just SQL statement counts. Index due jobs,
leases, pending work and expiry; write unchanged states only when progress or an
evidence transition actually needs persistence. Bounded work must still drain a
simultaneous five-sensor, ten-recipient alert burst within the delivery target.
Rehearse cleanup while delivery leases are active.

At this review, Workers Free has a 10 ms CPU limit for both HTTP and cron
invocations; D1 Free permits 50 queries per Worker invocation and a 500 MB database.
Cryptographic work and account-wide usage must be measured before claiming Free
is sufficient. Start with small batches and a maintained Web Crypto implementation.
If measured batches cannot meet latency targets within those limits, revise the
execution design or propose the specific paid-plan cost before rollout. Do not
silently upgrade billing. Sources: [Workers limits](https://developers.cloudflare.com/workers/platform/limits/)
and [D1 limits](https://developers.cloudflare.com/d1/platform/limits/).

Owner diagnostics include evaluator lag, oldest due job, attempts by outcome,
disabled endpoints, evidence resets, suppressed/coalesced sends and last successful
display receipt where available. Surface an evaluator delay over three minutes
from the dashboard's own request path, so a stopped cron does not have to report
its own failure. Redact all provider URLs and credentials from diagnostics.

A stopped Cloudflare service cannot reliably report itself through the same
service. An independent dead-man monitor or second delivery channel is a later
reliability improvement; the first release must state that blind spot plainly.

## Implementation sequence and acceptance gates

All items are **planned and unchecked**. Start implementation only after a later
instruction to do so. No stage requires disturbing the unattended bridge.

1. **Pure evaluator and fixtures.** Add contracts and a deterministic state
   machine under `packages/`, plus synthetic timelines under `tests/`. Review
   exact comparison, gap, clock and recovery behavior before any delivery code.
2. **Persistence and shadow mode.** Add migrations, fenced transactions, queue
   processing and a notification Worker. Wire it into the local harness and build
   tooling. Shadow mode records candidate incidents but creates no sendable jobs.
   Rehearse activation cutoffs, retention, interrupted processing and rollback
   against a private copy of the database. Keep existing health logging intact.
3. **Secure enrollment and provider adapter.** Add owner APIs, scoped `/notify/`
   routes and service worker, secret configuration and a fake push provider.
   Update security documentation, [AGENTS.md](../AGENTS.md) and the route contract
   for the explicit notification exception. Complete CPU/capacity measurements.
4. **Finnish UI and automated integration checks.** Add rule controls and compact
   recipient flows; verify public-page off, owner-session expiry, phone layouts
   and accessibility. Keep technical diagnostics in the owner view.
5. **Authorized shadow deployment and owner-only canary.** Keep sending disabled
   initially; observe at least 48 hours of evaluation without changing real
   thresholds to manufacture events. Test notifications on the owner's Android
   through an explicit test action and synthetic staging scenarios. Record actual
   browser/OS versions and latencies, including locked-screen delivery.
6. **Family opt-in.** Enable selected real rules and invite recipients only after
   the tests below pass. Each phone completes a test. Review the first week for
   false transitions, delivery failures, queue lag and usage. Keep a documented
   global send-off switch independent of ingestion and monitoring.

The expected file changes in a future implementation are new evaluator/delivery
modules in `packages/backend/`, schemas in `packages/contracts/`, a notification
Worker under `apps/`, narrowly scoped additions to both web Workers, UI and
notification service-worker assets under `apps/dashboard/`, new migrations,
synthetic tests, and build/local-harness/deployment support in `tools/`. Update
deployment, family, security, validation and capacity documentation alongside
those changes. No firmware file or deployed migration needs rewriting.

### Required tests

| Area                       | Evidence required before family rollout                                                                                                                                                                                                                                        |
| -------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| Hysteresis and persistence | Exact equality at both limits; noise within the band; interrupted trigger/recovery; high/low/humidity directions; extrema contrary to the latest value; configured duration and minimum window count.                                                                          |
| Data integrity             | Duplicate/equal-time/out-of-order observations; recent upload of old data; unknown/reconstructed/future clocks; boot and UTC jumps; partial/overlapping windows; metric-specific quality bits including coverage-loss 32; removed sensors. None can falsely complete recovery. |
| Outages                    | Gateway disappears with an active cold incident; five missing sensors produce one parent outage; a single reconnect does not clear it; sensor grace and eventual independent missing alerts; no stale-value reminders.                                                         |
| Transactions               | Concurrent cron executions, reused/deleted work IDs, expired/fenced leases, and crashes before/after state commit and provider acceptance. One incident and unique logical delivery intent survive; uncertain external sends may repeat only with the same identifiers.        |
| Delivery                   | Retry-After, timeouts, 5xx, invalid subscription, bad VAPID, exhausted TTL, recovery before opening was sent, old opening arriving after recovery, snooze/ack/reminders, bounded burst fan-out and queue overload.                                                             |
| Authorization              | Owner/viewer roles, invitation expiry/reuse/race, device scope, CSRF, rate limits, SSRF/redirect rejection, owner revocation, global send-off, private incident details and public-view disabled.                                                                              |
| Browser lifecycle          | Permission allowed/denied/default, later permission change, expired subscription, missing cookie, cleared site data, service-worker update, duplicate notification and same-origin click target. Expired owner Access sessions do not stop push.                               |
| Physical Android           | Background tab, closed tab, installed app, locked screen, Doze/battery saver, reboot, notification channel disabled, phone offline past TTL and online again. Distinguish attempted, accepted and actually observed delivery.                                                  |
| Time and capacity          | Helsinki spring/autumn quiet-hour boundaries and offset labels; cleanup with open incidents; five sensors at both collection profiles; ten phones; Free CPU/query limits and the combined storage ceiling.                                                                     |

Use the repository's TypeScript, backend, browser, build, license and formatting
checks for the eventual code changes. Mock-provider tests do not prove real
Android delivery, and a successful test notification does not prove weeks of
unattended reliability. Record dated, sanitized evidence and update
[STATUS.md](../STATUS.md) only with what has actually passed.

Rollback disables delivery first, cancels unsent jobs and stops notification
evaluation if necessary. Preserve observations, summaries and incident history.
Keep migrations additive and deploy-compatible with the previous application;
do not roll back by deleting measurement tables or restoring an old whole-database
snapshot over newly collected data. Previously accepted phone notifications may
still appear until their TTL expires. The existing bridge and dashboard readings
continue independently.
