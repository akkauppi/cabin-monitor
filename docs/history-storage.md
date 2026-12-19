# History comparison and stored summaries

Migration `0005_history_rollups.sql` stores hourly and daily summaries for every
sensor, alongside the original five-minute observations. Each summary retains
temperature and humidity counts, sums, minima and maxima, total sample count,
and first/last observation time. Means are always sums divided by counts.
An unavailable field contributes no fabricated zero or extreme.

Hours are fixed UTC hours; daily bounds use the site's IANA time zone
(`Europe/Helsinki` here). A local day can be 23 or 25 hours. The API returns
both `at` and `until`; stored-summary charts use those boundaries when deciding
whether points are consecutive. Stored hourly/daily summaries assign a five-minute
window by its last valid measurement time. Individual sample timestamps within a window are not stored,
so a window crossing an hour or midnight is not split between buckets.
The repeated autumn hour produces two separate UTC hourly summaries. Both
contribute to the same 25-hour local day. Detailed timestamps show the UTC
offset, distinguishing the two local `03:30` labels without moving either point.

Detailed history groups by the recorded **collection window end**, shared by
sensors on the same bridge. It filters the requested range by actual observation
time using the existing sensor/time index. This prevents last-packet jitter
around a five-minute boundary from separating sensors from the same collection
period or folding consecutive windows into a single apparent period. The `at`
and `until` fields are comparison bucket keys, not invented sample timestamps.
Near a range boundary, a valid point's bucket key can equal or exceed `to` even
though its observation is inside the requested half-open range.

`temperature_observed_at` and `humidity_observed_at` give the last recorded
observation containing each metric. Detailed charts plot the mean, extrema and
inspection marker at that time, rather than rounding the point backwards to
the bucket start. Inspection selects a shared collection period and displays
its contributing window bounds. It does not replace an absent period with a
nearby value. A mean still describes all samples contributing to its bucket;
it is not the instantaneous value shown on a current-reading card.

`temperature_window_start/end` and `humidity_window_start/end` retain the
earliest start and latest end of collection windows contributing each metric.
The chart joins consecutive collection windows, allowing one second for
timestamp rounding. Actual collection breaks, absent metrics and missing
summary buckets remain visible. These bounds describe collection windows, not
continuous sample coverage inside an aggregate. No measurement is created or
extended to the present. Original observations and stored hourly/daily
summaries are unchanged; detail bucket membership is computed at read time.
No migration or device update is required.

The current-period chart follows the existing one-minute current-reading poll
and refreshes when a sensor's latest measurement/receipt changes. An unchanged
poll does not immediately repeat all history queries. At least once every five
minutes the live range advances, so an actual outage grows at the right edge
even without new measurements. Background updates retain
the inspected period if it still exists, or follow the newest point if that
was selected. Failed history requests retry on a subsequent poll. Browsing
older ranges pauses following; **Nyt** resumes it. The live query's exclusive
upper bound is one second after server time, so observations from the server's
current second are included. The line stops at the last received observation;
the remaining margin reflects upload cadence, delivery or a real outage.

New observations, current state, evaluation work and both summaries commit in
the same D1 transaction. A failed summary prevents acknowledgement. Retries
encounter the immutable observation key and do not run the insert trigger again.
Late records update their original buckets. Unknown-time and empty windows
cannot contribute to dated summaries.

The dashboard compares up to five selected sensors with common axes and one
shared inspection interval. Missing readings remain absent; another sensor's
nearest timestamp is never substituted. Selection is stored only in the browser.
The 30-day view requests local-calendar daily summaries: a weighted mean line
and faint stepped min–max envelope. Each step covers the saved period; missing
periods split both the line and envelope. The current day has lighter shading,
a visible incomplete-day label and an inspection note. The current plotting
range ends at server time, rather than extending into the rest of today. Historical ranges
retain the API's complete calendar-period bounds.
Summary means are positioned in the middle of their displayed period; detail
continues to use actual observation timestamps. Shading describes observed
variation, not confidence intervals or continuous sample coverage.

Resolution responds to the measured chart container width. Views of at least
14 days use daily summaries; views longer than 24 hours also request days when
hourly periods would have less than two pixels each (a 180-pixel minimum plot
budget). Thus the week switches to days on a phone and returns to the server's
normal detail buckets on a wide display. Resizing across this threshold reloads
the same requested range. Point markers and intermediate date labels are omitted
when crowded; mean lines, extrema, gaps and shared inspection remain available.
**Näytä päivän mittaukset** opens the selected day's exact calendar bounds,
including 23-/25-hour DST days and the elapsed portion of today. The API's
retention fallback still applies; deleted detail cannot be recovered.

The optional `resolution=day` history query selects stored daily summaries;
unsupported or repeated resolution parameters return 400. Queries without it
retain the existing automatic resolution. The year view continues to use daily
summaries; weekly/multi-year aggregation is future work. Previous/next navigation
can explore earlier months or years. History queries remain site-scoped, accept at most 366 days and return at most 746 points.
Stored-summary ranges expand to whole hours/local days and return their actual
bounds. The current unfinished hour/day continues to accumulate measurements.

## Upgrade and backfill

This section is for databases created before migration 0005. A new empty database
applies all current migrations in order and has no old observations to backfill.
The existing field installation has already completed this backfill and migrations 0001–0007.

1. Save a private database backup. Apply migration 0005 before deploying the new
   gateway; the old gateway remains compatible with the additive schema.
2. Deploy the updated gateway. It derives the calendar metadata from the server's
   site time zone. New uploads now contribute immediately.
3. Read metadata for observations predating the deployment:

   ```sql
   SELECT s.id AS sensor_id,z.timezone,
     MIN(o.observed_at) AS first_at,MAX(o.observed_at) AS last_at
   FROM observations o JOIN sensors s ON s.id=o.sensor_id
   JOIN sites z ON z.id=s.site_id
   WHERE o.rollup_day_start IS NULL AND o.observed_at IS NOT NULL
   GROUP BY s.id,z.timezone;
   ```

   Save Wrangler's `--json` result privately, then prepare the guarded updates:

   ```sh
   node --import tsx tools/prepare-history-backfill.ts .local/ranges.json .local/history-backfill.sql
   ```

   Review/apply that file with the correct local/remote D1 configuration. Each
   update matches one sensor and local calendar day using the existing time
   index. Only rows whose calendar metadata is NULL can contribute. Re-running
   is safe, and simultaneous new uploads do not contribute twice. For a large
   installation, apply bounded groups of statements and resume as needed.

4. Run `tools/audit-history-rollups.sql` against that database. It compares
   bucket counts, time bounds, samples, sums and extrema against raw observations
   for both metrics; expect zero unaggregated records/mismatches and equal
   expected/stored bucket counts. This full comparison applies before future
   raw-retention deletion.
   Deploy the updated owner and family Workers after the backfill completes.

Existing immutable payloads/hashes, sensor assignments, credentials and sharing
settings are preserved. Changing the site's time zone later would require a
separate daily-summary migration; this release does not expose such a setting.

## Retention and owner cleanup

Migration `0006_retention.sql` enables bounded maintenance through the gateway's
existing five-minute Cron Trigger. Policy per site:

| Data                                                 | Normal five-minute upload      | One-minute profile |
| ---------------------------------------------------- | ------------------------------ | ------------------ |
| Detailed observations and associated evaluation work | 30 days                        | 7 days             |
| Hourly temperature/humidity counts, sums, min/max    | At least 5 years (1,830 days)  | Same               |
| Local-calendar daily counts, sums, min/max           | At least 10 years (3,660 days) | Same               |

A site with any active one-minute gateway uses the shorter detail period.
Switching profiles never shortens the hourly/daily horizons. Whole summary
buckets are deleted only after their end passes the applicable cutoff. Old
hours also require their covering daily summaries, unless the entire period
is already beyond the daily horizon. The latest reading of each sensor is
pinned even when older than the normal detail horizon.

Owners can open **Historia ja tallennustila → Vapauta tallennustilaa**, choose
30, 7 or 1 day of detail (no longer than the automatic period), review the
eligible count/payload size and confirm. Cancel makes no change. This advances
a persistent detail cutoff once; it does not change the normal rolling policy.
It cannot delete the protected five-/ten-year summaries. Closed browsers and
interrupted work resume on the schedule. Viewer/family accounts have no cleanup
API; the owner endpoint requires verified admin identity, same origin, mutation
header and an explicit confirmation body.

Each transaction removes at most 400 detail rows, 400 expired receipts, 400 old
hours and 400 old days. It rotates sites by last maintenance time. Summary
verification happens again inside the delete statement. A dated, nonempty
source must have server-generated calendar metadata (which is written in the
aggregation transaction), both saved buckets, sufficient sample/metric counts,
covering observation bounds and enclosing extrema. Missing or damaged summaries
keep their source and appear as blocked rows in the owner preview. This is an
operational integrity check, not a cryptographic audit of arbitrary database
edits. The full raw-to-summary audit remains appropriate before the first prune;
after pruning, raw rows alone cannot reconstruct all saved totals.

A delete trigger atomically writes a compact immutable-ID/content-hash receipt
and removes corresponding evaluation work. Current-row foreign keys remain
intact. Exact retries matching receipts are acknowledged without inserting or
aggregating; conflicting hashes are rejected. Dated receipts expire 90 days
plus five minutes after the original window end, beyond every allowed replay.
The ingestion timestamp checks run before insertion. Unknown-clock diagnostics
have no dated contribution and age by receipt: their deduplication guarantee is
bounded to 90 days plus five minutes from original receipt; a much later retry
may create another undated diagnostic, never another dated min/max value.

History requests automatically fall back to hours for dates before the retained
detail cutoff, and to days before the hourly cutoff, even when zoomed into a
short interval. Both owner and family use the same reader. Cutoffs only advance;
choosing a longer period cannot recreate detail already removed.

The preview reports payload bytes, not a promise of an equal reduction in the
allocated database size. Small replay receipts remain temporarily, and SQLite
can reuse freed pages for subsequent writes. Storage totals come from D1's
`size_after` metadata. No `VACUUM`, database reset or destructive summary option
is exposed.

### Checking D1 reads during cleanup

The 400-row limit bounds deletions. D1 also counts the rows examined to find
them. Keep the expiry condition and index on **both** the outer `DELETE` and
the subquery that selects keys for replay receipts, hours and days. The two
levels share the same cutoff parameter. The subquery still enforces the site,
batch size, ordering and any required daily coverage.

When checking a release, run `EXPLAIN QUERY PLAN` on the three statements.
The first step for receipts should search `observation_receipts_expiry` by
`expires_at`. Each summary delete should search `history_rollups_expiry` by
`period` and `bucket_end`. A `SCAN` can walk the entire index even when
the inner search returns no keys. The local planner can choose a different
plan from production.

Compare complete five-minute intervals in D1 Row Metrics with successful
gateway cron runs and incoming observations. A low read count alone can also
mean that requests are failing. Use Query Insights to identify expensive SQL.
Individual query figures can be sampled. The number of expired records,
other sites and a cleanup backlog can all affect the cost of a run.
See the [19 December investigation](evidence/retention-20261219.json) and
[Cloudflare's metrics guide](https://developers.cloudflare.com/d1/observability/metrics-analytics/).

## Five-sensor capacity

`tools/capacity-retention.py` builds the complete retained data set in SQLite,
including pending evaluation work, all indexes, a full extra day of retry
receipts, five years of hours and ten years of local days. It uses maximum-length
gateway IDs and shuffled/random keys rather than assuming dense sequential
indexes. These are local measurements, not remote billing figures:

| Five sensors                    | Allocated database | Remaining from 500 MB |
| ------------------------------- | ------------------ | --------------------- |
| 5-minute uploads, 30-day detail | 131.8 MB           | 368.2 MB              |
| 1-minute uploads, 7-day detail  | 311.6 MB           | 188.4 MB              |

Both fit below the 350 MB planning ceiling (30% reserve). The automatic horizons
bound normal growth: 500 MB is not a countdown to deletion of the retained years.
Unexpected database damage, growth in sensor identities/assets, different
payload sizes and prolonged maintenance failures still need monitoring. This
measures storage, not a guarantee about Free-plan daily read/write quotas.
[Standard evidence](evidence/capacity-retained-five-sensors.json),
[fast-profile evidence](evidence/capacity-retained-five-sensors-fast.json),
[Cloudflare limits](https://developers.cloudflare.com/d1/platform/limits/).

Migration 0007 adds bounded operations data: one bridge's 30-day health samples
and index measure 7,380,992 bytes. Including this overhead, the totals are
**139,173,888 bytes (139.2 MB)** at five minutes and **318,992,384 bytes (319.0 MB)**
at one minute. Both retain the 350 MB planning margin. Health/events have their
own bounded cleanup; firmware binaries live outside D1. [Operations capacity](evidence/capacity-operations.json).

## Migration 0006 deployment

1. Complete migration 0005/backfill and the initial aggregate audit above.
2. Save a private export and rehearse 0006 with integrity/foreign-key checks.
3. Apply 0006 before updating the three Workers. It adds receipts, state, expiry
   indexes, validation/retirement triggers and a verification view; it does not
   prune any existing data during migration.
4. Deploy gateway, owner and family. Preserve the gateway's five-minute cron.
   The next scheduled run starts default retention. No manual shorter retention
   is applied without the owner's in-product confirmation.
5. Verify `retention_state.last_run_at`, current readings, both history readers
   and D1 metrics. Keep independent backups: retention is not a backup.

Tests cover weighted summaries, retry/conflict behavior after pruning, late
windows, missing summaries, transaction rollback, bounded resume, current-row
pins, unknown-clock diagnostics, retention boundaries, site/role/CSRF checks and
family history after owner cleanup. The complete-horizon capacity evidence also
captures query plans and local preview/cleanup timings.
