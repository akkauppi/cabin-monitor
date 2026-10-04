# Unattended bridge test

The intended deployment is continuous USB power from a mains adapter for 1–3 months. Alerts currently remain dashboard-only. The owner subsequently selected Web Push for a [documented future implementation](web-push-plan.md); no email, Telegram or push notifications are enabled. The family page remains read-only and does not expose bridge diagnostics.

## Recovery

Firmware 0.4 adds a 45-second panic watchdog covering startup, acquisition, storage, display, maintenance, USB diagnostics and the uploader. Network operations have 10-second socket timeouts; the uploader feeds the watchdog between bounded operations. A stalled task causes a restart, while ordinary offline waiting continues sensor collection and flash queuing. Wi-Fi reconnects every 15 seconds. HTTP retries back off to five minutes (authentication errors wait ten minutes). Display initialization failure no longer stops monitoring.

Configuration and the journal are never erased automatically. The queue holds 22,716 records: nominally about 15.8 days with five sensors at five-minute intervals, excluding extra recovery/configuration windows. A power cut can lose the current incomplete window and records not yet committed to flash. A full queue discards the oldest records and exposes its loss counter.

## Owner dashboard

Open **Laitteen tila ja ilmoitukset**. Health arrives once a minute independently of observation uploads. Details include firmware, uptime, clock, BLE scanning, display/storage status, queue occupancy, discarded records and internal memory. The last 24 hours show sample count, observed boot identities, maximum queue and minimum memory. Multiple reboots between reports cannot be counted exactly.

The cloud checks once every five minutes for this installation. Defaults are a bridge missing for more than 15 minutes and a sensor measurement missing for more than 20 minutes. Both thresholds are owner-configurable. A bridge outage suppresses new duplicate sensor alerts; existing sensor alerts close only after fresh measurements arrive. Outage and recovery transitions are recorded once, not every poll. A stale reading uploaded from the backlog does not become a fresh sensor measurement.

Health samples use five-minute buckets, keeping the largest queue and lowest memory observed in each bucket. They expire after 30 days. Events expire after 90 days and are capped at 500 per site; the UI shows the latest 50. Cleanup runs in bounded batches. These diagnostic limits do not shorten the five-year hourly or ten-year daily temperature retention. Firmware assets are stored as Worker static assets, outside D1.

## Authenticated updates and rollback

The first USB upgrade installs the rollback-capable bootloader and a signed baseline application. Partition layout, Wi-Fi credentials, device token, sensor assignments and the measurement journal stay intact. Hardware Secure Boot and eFuse anti-rollback remain disabled; the application requires RSA-3072-signed OTA images through ESP-IDF's signed-update verification.

The owner selects an available version and confirms it in the dashboard. The server requires a verified Access administrator, same-origin mutation headers, an available release and a recent healthy bridge. Each request has a new random ID and expires after 24 hours. Only that authenticated bridge can fetch its selected binary. Asset routing always passes through the Worker; redirects are not followed and credentials are never sent to another host.

The device stores the attempt before downloading. Each request receives one attempt across reboots. TLS validation, SHA-256, image signature, ESP32-S3 format, project name, version and ELF identity must pass before changing the boot slot. Downloads go to the inactive slot, have a three-minute total deadline and incremental flash erasure. A failed or interrupted attempt requires a new owner request; it does not repeatedly reboot the bridge.

A candidate stays pending until at least 90 seconds of operation, healthy storage and display tasks, running BLE/acquisition and a cloud acknowledgement of a dated measurement collected during the current boot. With no sensors configured, an acknowledged empty ingest is sufficient. Failure to validate within five minutes triggers rollback. A reset or crash before validation lets the bootloader roll back on the next boot. Configuration/journal formats remain compatible between the baseline and candidate. Future releases must preserve that compatibility or explicitly design a reversible migration.

Prepare releases with the pinned SDK Python environment:

```sh
python tools/prepare-firmware-release.py
```

This verifies the signature and creates a bounded catalog of three immutable releases under `packages/backend/firmware-releases.json`, with binaries in `.local/ota-assets/firmware`. Build and test the web workers before deployment. Keep the signing key `.local/ota-signing-key.pem` private and retain a secure backup: losing it prevents signing future updates for deployed bridges. It is never copied into firmware packages or static assets.

## Bench acceptance on 4 October 2026

The bench-accepted release was **0.4.3**, delivered through authenticated OTA and confirmed by both the S3 and cloud. All four sensors configured during the work had dated measurements from the final boot in the family view. The upload queue was empty, loss and quarantine counts were zero, and no alerts remained active. The later unattended 0.4.4 update is recorded below.

- Suspending the uploader caused the actual task watchdog to restart the bridge; monitoring and cloud contact recovered in 66.9 seconds from fault injection.
- A 90-second Wi-Fi interruption recovered in 93.2 seconds without a reboot. Sensor readings continued during the interruption and the queue drained afterward.
- Restarting the pending 0.4.2 OTA candidate returned to the working 0.4.1 slot and reported rollback. A new request then installed and validated 0.4.2 successfully. The final 0.4.3 update also validated, with the stronger requirement for a current-boot measurement acknowledgement.

The [release evidence](evidence/unattended-20261004.json) records image hashes, measured results, cloud checks, automated validation and the remaining physical/elapsed-time checks. Private full-flash and pre-migration database backups remain under `.local`; they contain device credentials and are not published with the evidence.

## Unattended test started on 4 October 2026

The owner moved the S3 to its external power supply, removed the battery to perform a full power cycle, and reported WLAN and cloud OK on the display. The cloud independently confirmed a different boot identity and reset reason `ESP_RST_POWERON`. The estimated boot time was **13:03 Finnish time on 4 October 2026**, calculated from the heartbeat receipt time and device uptime.

At the 13:05 cloud check, all four configured sensors had fresh measurements from that boot, visible in the family view. The oldest measurement was 12 seconds old. Firmware remained 0.4.3, storage/BLE/display checks were healthy, the queue was empty, loss and quarantine counters were zero, and there were no active alerts. The [power-cycle and start evidence](evidence/unattended-start-20261004.json) preserves this baseline without publishing device or sensor identifiers.

This completes one cold-start recovery test on the external supply with the battery disconnected. Whether the battery was reinstalled afterward was not specified. It does not establish recovery from every possible mains or router failure.

## Authorized upload-timing update that evening

The owner reported frequent **Odottaa päivitystä** labels. A read-only audit of
125 windows per sensor over the current boot found continuous collection and
zero reported loss, but the separate upload timer accumulated HTTP duration.
Collection used 300-second windows; uploads were a median 308 seconds apart,
and completed windows reached the cloud 4–307 seconds later. This accounted for
roughly 17% waiting time before adding the browser's one-minute poll.

The owner authorized OTA. Signed firmware **0.4.4** was installed and confirmed
at **23:49 Europe/Helsinki on 4 October**. All four sensors had dated current-boot
readings, the image identity matched the release, and storage, BLE and display
were healthy with zero loss/quarantine and no active alerts. New durable records
now wake an idle uploader after a successful drain. Retry/backlog deadlines,
immutable observations, journal/configuration formats and freshness thresholds
remain unchanged. [Dated timing and OTA evidence](evidence/upload-timing-20261004.json).

The continuous 48–72-hour soak restarts from this update's confirmation, reaching
its milestones around **23:49 on 6–7 October 2026**. The overall unattended test
still began at 13:03 on 4 October. Check daily that readings continue, no
unexplained boot changes or new loss counters appear, memory does not trend down,
and queues clear after connectivity returns. The cloud collects health
continuously and records dashboard-only alerts. Neither the soak nor the planned
1–3-month run is complete until the time has elapsed and records are reviewed.
