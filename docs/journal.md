# Durable gateway journal

The journal is implemented in `firmware/components/cabin_journal`, with portable C logic and a small ESP-IDF `esp_partition` adapter. It stores completed observation windows, never individual advertisements. Version 2 uses explicit little-endian fields and CRC-32; the opaque application payload is separately versioned by the record codec. This is original project code, not a third-party filesystem. The underlying partition API and its erase alignment/encryption constraints were checked against [ESP-IDF v5.5.2 partition documentation](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32s3/api-reference/storage/partition.html). Physical flash fault behavior and endurance remain untested.

## Partition and capacity

The existing 16 MiB layout keeps two 3 MiB application slots, NVS and OTA metadata, then reserves `queue` at `0x620000` with length `0x9e0000` (10,354,688 bytes). The journal adapter refuses encrypted partitions because acknowledgement and quarantine markers require programming erased bits in place. It also checks 4 KiB erase alignment. This limitation does not enable or burn security eFuses; physical possession can expose queued readings. Credentials remain outside this partition.

| Allocation                 |                                               Bytes / count |
| -------------------------- | ----------------------------------------------------------: |
| Sector                     |                                                 4,096 bytes |
| Sector header              |                                                    64 bytes |
| Record slot                | 448 bytes, including up to 384 bytes of application payload |
| Record slots per sector    |                                                           9 |
| Metadata sectors           |                                                           2 |
| Quarantine sectors         |                                          2; up to 18 copies |
| Data sectors               |                                                       2,524 |
| Normal record capacity     |                                                      22,716 |
| Five sensors, one minute   |                                75.72 hours nominal capacity |
| Five sensors, five minutes |                  378.6 hours / 15.775 days nominal capacity |
| Four sensors, five minutes |               473.25 hours / 19.71875 days nominal capacity |

The host capacity test actually appends and reopens 21,600 records, representing 72 hours of five sensors at one minute, without loss. It then fills the complete partition and checks the first reclamation. These are logical capacity tests, not a claim of measured gateway uptime, battery endurance, or flash write throughput. Interrupted appends consume their slot until its sector is reused, so repeated power interruption reduces usable capacity. Acknowledged history continues to occupy slots until normal sequential reuse.

## Commit, acknowledgements and recovery

Each record has an immutable sequence, payload length, optional quarantine reason, payload CRC, and a commit marker written only after the body. Sector generations map sequences directly to physical slots, avoiding a RAM copy of the partition. Observation identity remains inside the application payload and is never changed by transport retries. The journal sequence is a local storage handle, not the cloud observation ID.

Append success means both body and commit writes succeeded. Reopening validates all sector headers and committed records. A partial append remains an unusable slot with a visible `torn_slots` diagnostic; earlier committed records remain readable. Acknowledgement is a separate four-byte marker programmed only after an explicit server acknowledgement. Partial markers remain pending, so retrying can duplicate transport but cannot silently acknowledge a partial marker. The same immutable payload can be read again after reboot. A failed storage call makes the instance read-only until reopened.

Unknown nonblank partitions, invalid sector headers, and committed records with failed checksums produce a storage-corruption error without formatting. Initialization only occurs on an entirely erased partition. An interruption during the very first metadata initialization can leave no trustworthy checkpoint and therefore also fails closed; no previously committed observation exists in that case. Owner-directed recovery must first preserve a raw partition image before considering destructive reinitialization. There is no automatic repair that discards unidentified data.

Metadata snapshots alternate across two sectors, with 63 snapshots per sector and a dedicated fixed rotation-intent marker. Rotation intent authorizes erasing only the other metadata sector. That marker remains usable even if repeated interrupted writes consume every ordinary entry. Reboot selects the newest valid snapshot and completes an interrupted authorized rotation. Old checkpoints are never erased before a trustworthy newer source or rotation intent exists.

Before reclaiming any data or quarantine sector, the journal commits the exact erase target, its new generation, and the updated loss counters. Only then does it erase and initialize that sector. A second checkpoint clears the intent before a new record can be appended there. On reboot, only that recorded target may be erased again. This ordering prevents an interrupted erase from being mistaken for unrelated filesystem corruption, and prevents uncounted removal of older history.

## Full queue and quarantine

Sequential reclamation erases one nine-record sector. Once the ring is full, the oldest sector is the last-resort victim; each still-unacknowledged, nonquarantined record in it increments persistent `loss_count` before erasure. Already acknowledged or explicitly quarantined records do not count as newly lost history. An acknowledged record located in another sector does not make arbitrary sector compaction safe; the implementation favors predictable bounded work over compaction. The minimum fresh capacity freed by reclamation is nine slots, so depth can fall by up to nine at once. The next current record can then be persisted.

An irrecoverable server rejection copies the entire payload and numeric reason into the separate quarantine ring before marking the normal record excluded from retries. A crash after the copy commits is repaired by excluding its matching original on mount. The quarantine ring keeps up to 18 records and replaces its oldest nine-copy sector as necessary. `quarantine_evicted` persistently counts copies removed; eviction never resurrects the original into upload retries. Quarantine is bounded diagnostic retention, not unlimited rejected-history storage. Exposing or exporting these copies to an owner is a separate interface concern.

The caller may also checkpoint a count of completed observations lost before append through `cabin_journal_note_loss`. If that call reports an I/O failure, the checkpoint might nevertheless have reached flash; after reopen the caller must compare the persisted loss count with its pre-call baseline before retrying. This avoids counting the same acquisition loss twice.

## Scheduling and RAM limits

All calls are synchronous and must have one storage-task owner. BLE callbacks must never call the journal. `next` supports oldest-first and newest-first cursors; `read` verifies an immutable sequence at its directly mapped physical slot. Fresh per-sensor records can therefore be selected before draining older records. Scan and upload batch sizes remain the application's responsibility. Opening validates the whole partition once; individual iteration follows sequence order, not a repeated complete-partition search.

The journal uses no heap allocation or partition-sized in-memory index. Its context and record buffers have fixed sizes. `firmware/main/storage.c` owns the journal in one task with a 12 KiB stack, two bounded command slots and two bounded reply slots. Requests carry copied values and correlation IDs; a caller timing out cannot leave a dangling stack pointer in the storage task. TLS remains in the uploader task. The partition adapter yields and feeds the subscribed storage-task watchdog every 128 reads during opening or iteration.

Acquisition sends completed windows through the 20-record ingress queue. The actor retains at most one additional uncommitted record and drains already-queued windows before selecting a batch. Maximum observation exposure before commit is therefore the currently open windows (up to five) plus up to 21 completed records. A storage I/O error keeps the pending record, displays a storage failure, and attempts reopen at most once per 30 seconds; identified corruption stops automatic retries. Local acquisition/display can continue. If ingress fills, the producer counts each dropped completed record without blocking; the actor checkpoints those losses when writes recover. The pending loss count is itself volatile while storage is unavailable, so power loss in that condition can lose both uncommitted observations and their not-yet-checkpointed count.

Batch selection first examines at most the newest 256 pending records for the latest window containing a valid measurement from each configured sensor, then fills the ten-record batch from oldest history. This bound includes ordinary recent windows for the configured five-sensor limit; a sensor absent from that search continues to drain through the history path. An empty partial window created just after reconnect must not hide the preceding window's still-fresh measurement behind the historical backlog. Empty windows retain their original empty contents and drain in historical order. Removed sensor assignments do not prevent history from reaching the server for explicit acceptance/rejection. Codec-invalid committed payloads are copied into quarantine with a reserved diagnostic reason before selection proceeds. Per-record server acknowledgements and rejection reasons are applied by the same actor. If an append committed but its storage call nevertheless reported failure, retaining and retrying its immutable observation may create two local copies; cloud idempotency makes their effects identical.

Flash program/erase latency, BLE coexistence during writes, watchdog behavior, and physical power interruption remain hardware gates.

## Write and wear model

A normal completed observation programs 416 bytes of body plus four bytes of commit. Successful acknowledgement adds four bytes. Nine records share one sector erase and header initialization. Each sector preparation adds two 64-byte metadata checkpoints. Metadata sectors each absorb roughly one erase per 126 checkpoints, excluding recovery, quarantine, and externally reported loss.

At five sensors/five-minute windows, 1,440 records/day imply approximately 160 data-sector initializations/day, 320 metadata checkpoints/day, and about 2.54 erases per metadata sector/day. At five sensors/one-minute windows the corresponding estimates are 800, 1,600 and 12.70. A particular data sector cycles approximately once per 15.775 days at five-minute resolution, or once per 3.155 days at one minute. These are arithmetic workload estimates; the actual installed flash's endurance rating, electrical conditions, extra recovery writes, retention, and erase distribution must be measured or verified before making a service-life claim. Persistent failures stop mutation instead of spinning on flash.

## Reproducible host evidence

Run:

```sh
firmware/tests/journal.sh
firmware/tests/journal_actor.sh
```

The test executable is built with strict compiler warnings, AddressSanitizer and UndefinedBehaviorSanitizer. The NOR emulator enforces one-to-zero programming and 4 KiB erasure, and injects power interruption at every byte boundary through:

- 421 record append positions and five acknowledgement positions;
- 4,709 sector-reclamation positions;
- 8,809 combined metadata rotation / data reclamation positions;
- 425 quarantine-copy / exclusion positions;
- 150 consecutive interrupted metadata writes across rotation.

It also tests durable retry payloads, idempotent acknowledgement, ordered selection, mixed acknowledged/unacknowledged reclamation, persistent loss/quarantine counters, corrupt committed-record rejection, unknown nonblank partition rejection, and the complete target-partition capacity. These tests model interrupted program and erase operations; they do not substitute for a real board power-cut test, multi-day soak, or flash-device electrical characterization.

`journal_actor.sh` compiles the actual actor's batch-selection and acknowledgement routines against minimal host declarations and the real journal/record codec. It verifies newest-per-sensor selection before history, bounded batches, continued upload of removed sensors' history, rejection quarantine, duplicate completion handling, unknown-time codec round trips, and loss aggregation. Uncalled FreeRTOS task paths are removed by the linker. This test explicitly does not claim to simulate the FreeRTOS scheduler, timeout interleavings, or real flash timing.
