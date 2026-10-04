# Test the ESP32-S3 and nearby RuuviTags over USB

This procedure uses the ESP32's own BLE receiver. It needs no Cloudflare account
or Internet connection. Temporary discovery lists candidates; **only IDs you
explicitly register become local monitored sensors**. The host tool never flashes
firmware, selects a USB port automatically, or registers nearby devices for you.

Local mode displays registered readings on the RLCD and makes diagnostics
available over USB. It does not upload to a cloud service or record observation
history in the flash journal. The host report is a bounded record of sampled USB
diagnostics while this computer remains connected. It is not a replacement for
the deployed gateway/cloud history path.

Wi-Fi and cloud configuration can also be sent explicitly using `--setup` with
a private JSON file; see [setup over USB](provisioning.md#setup-over-usb).
That operation saves settings and restarts the bridge. Run it separately from
discovery/monitoring, and check connectivity after reconnecting. Credentials are
excluded from the report; only the redacted operation name is retained.

BLE scanning pauses while the physical Wi-Fi setup session is requested/open,
so a phone can join reliably. For a BLE bench run, close setup by selecting local
mode, finish cloud setup, or wait for its ten-minute expiry. `STATUS` reports
`ble_scanning`, setup time remaining, association count, last disconnect reason
and DHCP lease count without revealing setup credentials.

## Current evidence

The source and host tests can be exercised without hardware. Successful
compilation or a mock serial response does not establish that the board receives
a real tag, that the display is readable, or that it recovers after power loss.
See [STATUS.md](../STATUS.md) and the [validation ledger](validation.md) for actual
results. In a restricted coding session, host USB metadata can be visible while
the device node itself is unavailable; run these commands in a normal terminal
on the computer physically connected to the board when that occurs.

## 1. Prepare Python and identify the device

Use the ESP-IDF Python environment if already installed. Alternatively, create a
project-local environment:

```sh
python3 -m venv .local/bench-venv
. .local/bench-venv/bin/activate
python -m pip install pyserial==3.5 esptool==4.12.0
```

These are the versions inspected in the development environment. `pyserial`
provides USB serial communication; `esptool` is only needed for the separate,
explicit flashing step.

List serial ports:

```sh
python tools/s3-bench.py --list
```

Identify the connected Waveshare **ESP32-S3-RLCD-4.2**, checking its physical model
label as well as USB information. A USB description identifying Espressif alone
does not identify the board model, display or flash size. Prefer a stable
`/dev/serial/by-id/...` path on Linux when available. Set the actual selected path:

```sh
export CABIN_SERIAL_PORT='/dev/serial/by-id/REPLACE_WITH_THE_SELECTED_DEVICE'
```

Stop any other serial monitor before proceeding. If opening the selected port is
denied or it is absent, resolve access in the host OS first. Do not select another
device merely because it is accessible.

## 2. First installation or deliberate recovery

Skip this step if the matching Cabin Monitor firmware is already installed. The
bench commands will not work against unrelated firmware.

The full package replaces bootloader, partition table, OTA metadata and application.
This procedure is for a new board or deliberate recovery. Routine updates to the
unattended deployment use signed OTA; do not reset its OTA slots with `flash_args`.
The following replaces the selected board's firmware. The owner must
intend that replacement. Confirm the exact hardware and the **16 MB flash**
reported by this read-only probe:

```sh
python -m esptool --chip esp32s3 --port "$CABIN_SERIAL_PORT" flash_id
```

If the chip is not ESP32-S3 or the detected flash is not 16 MB, stop and resolve
the board identity before flashing this target's layout. The probe may reset the
board. It does not prove the display pinout matches.

Use the prepared generic package directory, or build and package it following
the [firmware instructions](../firmware/README.md). Build a fresh signed package with the current firmware instructions, into
`.local/firmware-preview/`. The deployed 0.4.3 package is privately archived at
`.local/firmware-unattended-0.4.3/`; older previews are historical and some contain
known startup defects.
See [flash evidence](evidence/s3-flash.json) for the current physical test status.
From the repository root:

```sh
cd .local/firmware-preview
sha256sum -c SHA256SUMS
cat flash_args
python -m esptool --chip esp32s3 --port "$CABIN_SERIAL_PORT" --baud 460800 write_flash @flash_args
cd ../..
```

Require all checksums to pass before writing. The generated `flash_args` must
contain only the generic bootloader at `0x0`, partition table at `0x8000`, OTA
metadata at `0xf000`, and application at `0x20000`. There is no private NVS image in
the package. Do not add an `erase_flash` command: it would destroy configuration
and queued history. Installing a different partition table can make an unrelated
firmware's old data unusable even without a full erase. Existing data from another
application is not automatically migrated or silently formatted.

Use the vendor's BOOT/reset procedure if the selected board needs manual download
mode, as described in [hardware notes](hardware.md). No security eFuses or flash encryption are enabled. The signed-update and
rollback-capable bootloader are included; hardware Secure Boot stays disabled.

## 3. Check status, then discover the two tags

After restart, request status:

```sh
python tools/s3-bench.py --port "$CABIN_SERIAL_PORT" --output .local/s3-status.json
```

On Linux the tool retains asserted DTR/RTS for Espressif native USB Serial/JTAG
(`303a:1001`). Lowering those lines sequentially when opening this interface can
reset the S3 and cause a USB protocol error. USB-UART adapters retain the prior
control-line settings. A physical native-USB run confirmed continued uptime
across reconnects and a bounded discovery/monitoring session.

The default command only reads status. A fresh board normally reports
`unconfigured`; a previously selected local configuration reports `local`.
No response means the test has not succeeded: check the port, installed firmware
and competing terminal programs.

Run a temporary scan:

```sh
python tools/s3-bench.py --port "$CABIN_SERIAL_PORT" \
  --scan 120 --expect-sensors 2 --output .local/s3-discovery.json
```

The firmware scans for candidates for 120 seconds, and the tool samples the
candidate list about every ten seconds. Allowed discovery duration is 1–300
seconds. Starting another scan clears the previous discovery candidate list.
Candidate results remain inspectable after the scan ends, but registration
requires a packet heard within the last five minutes.

The output includes sensor IDs, readings, RSSI, and separate packet and measurement
ages. RSSI is signal strength, not a distance estimate. Repeated copies of a
frozen measurement can keep packet age low while measurement age grows. Null
fields print as `unknown`; the report preserves them as null.

`--expect-sensors 2` requires evidence of at least two distinct tags with recently
received packets during this run. It exits with code 3 if fewer are heard. A
successful count alone does not identify which tag is indoors/outdoors or prove
continuous reception. Review the IDs and values before choosing assignments.

## 4. Explicitly register the intended tags in local mode

Select local operation without cloud credentials:

```sh
python tools/s3-bench.py --port "$CABIN_SERIAL_PORT" --local \
  --output .local/s3-local-mode.json
```

`--local` writes this deliberate mode choice. It is permitted only for an
unconfigured or already-local device; it cannot replace an existing cloud-managed
configuration. Reopening a serial port is not intended to reset the board, but
driver behavior still needs a physical check.

Replace both example IDs below with the selected 12-digit IDs from your scan.
Use no colons inside an ID. Register within five minutes of reception, or scan
again first:

```sh
python tools/s3-bench.py --port "$CABIN_SERIAL_PORT" \
  --register 'REPLACE_ID_1:Near tag' \
  --register 'REPLACE_ID_2:Outside tag' \
  --output .local/s3-registration.json
```

The placeholders intentionally fail validation until replaced. Names support 1–24 characters from printable ASCII plus ÄÖÅäöå, up to 48 UTF-8 bytes. The device accepts up to five registered
sensors; an ID that discovery did not recently hear is rejected. Registration is
saved locally. It does not publish that ID or create a cloud registration.

Wait for a new measurement from each tag and inspect the RLCD. Confirm that the
names, signs and numbers are readable and that stale or unknown states are
distinct. A USB diagnostic cannot prove what appeared on the physical screen.

## 5. Monitor without leaving discovery open

With the two selected tags registered, record an eight-hour USB session:

```sh
python tools/s3-bench.py --port "$CABIN_SERIAL_PORT" \
  --monitor 28800 --expect-sensors 2 --output .local/s3-overnight.json
```

Keep the terminal running and prevent this computer from sleeping if you intend
continuous host sampling. Monitoring is bounded to 1–86,400 seconds and polls
registered readings and system health about every ten seconds. Press Ctrl+C to
stop early and save an `interrupted` report. Discovery itself need not remain
active for registered tags to be monitored.

The JSON report is atomically replaced after each poll and at exit. On POSIX its
file mode is `0600`. It stores the latest status, latest readings, all distinct
recently heard IDs, command results and the most recent 1,000 response samples.
Older omitted samples are counted explicitly. Host `received_at` is when the
computer received diagnostics; sensor age and device uptime remain separate.
It must not be interpreted as an exact sensor measurement timestamp.

Review these indicators before drawing conclusions:

- Each expected tag has measurements that progress, not only repeated packets.
- Measurement ages stay below the five-minute stale threshold under normal
  conditions, and honestly grow when a tag is absent.
- Boot IDs and uptime reveal unexpected restarts; a report spanning a reboot
  does not imply uninterrupted collection.
- Heap, PSRAM, queue, storage and packet-loss diagnostics are present in status.
- The RLCD remains responsive and its values agree with the USB readings.

Local-only mode deliberately does not exercise Wi-Fi uploads, HTTPS, remote
acknowledgements, cloud alerts or durable observation history. Validate those
separately after [Cloudflare setup](cloudflare-setup.md). USB-powered observation
does not measure 18650 endurance, RTC backup or recovery after battery depletion.

## Result codes and protocol checks

| Exit code | Meaning                                                                |
| --------- | ---------------------------------------------------------------------- |
| `0`       | Requested commands completed; any requested distinct-tag count was met |
| `2`       | Input, connection, device rejection or response timeout error          |
| `3`       | Fewer recently heard tags than `--expect-sensors` requested            |
| `130`     | Interrupted by the operator; partial report preserved                  |

The tool recognizes only complete `CABIN {JSON}` lines, each bounded to 8 KiB.
Ordinary firmware logs are ignored and not copied into the report. It does not
retry configuration commands silently after a missing acknowledgement: read status
and readings to determine what was saved before deciding to repeat an action.
The protocol has no request IDs; use one serial client at a time.

Host verification requires only Python's standard library:

```sh
python3 tools/test_s3_bench.py
```

Those tests cover malformed and oversized serial input, command bounds, explicit
registration, lost acknowledgements, stale/unknown evidence and private bounded
reports using a mock device. They are not real USB or BLE test results. Reports
and sensor inventories stay under ignored `.local/`; do not commit them to the
public repository.
