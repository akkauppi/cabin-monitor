# ESP32-S3 firmware

Firmware **0.4.4** targets the Waveshare **ESP32-S3-RLCD-4.2**. It receives explicitly registered Ruuvi RAWv2 sensors, displays Finnish readings/freshness, journals immutable observation windows and uploads authenticated HTTPS batches. Acquisition, display, storage and network work use separate tasks; up to five assigned sensors are supported.

The current four-sensor installation is in an unattended field test. On-device watchdog recovery, a 90-second Wi-Fi interruption, signed OTA/rollback and a battery-disconnected cold start passed. The corrected browser setup portal, detailed RTC/battery measurements, physical flash-write interruption and long soak still have separate limits. See [current status](../STATUS.md) and [unattended operation](../docs/unattended-test.md). Routine source work must not interrupt the field unit.

## Build with the pinned SDK

Use ESP-IDF v5.5.2, commit `30aaf64524299d3bde422ca9a2848090d1bc5d0f`, with its bundled NimBLE and Xtensa tools:

First prepare the signing key **before** building. For the existing installation, restore its original private key securely; do not generate a replacement. For a new independent installation only, run from the repository root:

```sh
mkdir -p .local
(umask 077; set -C; openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:3072 > .local/ota-signing-key.pem)
```

Shell no-clobber (`set -C`) prevents overwriting an existing key. Keep a secure backup outside the deployed Worker and firmware package. CI creates a disposable key, so its candidate images cannot update a production bridge signed with another key. Hardware Secure Boot and eFuse anti-rollback remain disabled.

```sh
git clone --branch v5.5.2 --recursive https://github.com/espressif/esp-idf.git /tmp/cabin-esp-idf
cd /tmp/cabin-esp-idf
git rev-parse HEAD  # compare with the repository's firmware/SDK_VERSION
./install.sh esp32s3
. ./export.sh
cd /path/to/cabin-monitor/firmware
idf.py set-target esp32s3  # first configuration only; regenerates sdkconfig
idf.py build
```

The image contains no deployment credentials, private floor plans, sensor inventories or account information. `sdkconfig.defaults` selects 16 MiB flash, octal PSRAM, observer-only NimBLE, certificate validation, radio coexistence and a panic watchdog. There are no managed-component downloads outside ESP-IDF. `partitions.csv` retains two 3 MiB application slots and a 10,354,688-byte journal partition. Firmware 0.4 implements authenticated, signed OTA updates with bootloader rollback; see [unattended operation](../docs/unattended-test.md).

The key path in `sdkconfig.defaults` is `../.local/ota-signing-key.pem`, relative to the firmware directory. An existing generated `sdkconfig` does not automatically inherit new defaults; review it deliberately without erasing the device configuration. Local source/build changes do not flash the S3.

The first hardware boot exposed insufficient internal memory for the HTTPS task
stack. The corrected defaults reserve 128 KiB for internal allocations, prefer
PSRAM for ordinary allocations above 1 KiB and Wi-Fi/LwIP buffers, and allocate
NimBLE host data in PSRAM. Task stacks remain internal. mbedTLS uses PSRAM:
the measured largest free internal block was only 11 KiB, smaller than its
16 KiB input record buffer. Certificate validation and TLS record limits remain
enabled at their normal sizes.
USB `STATUS` includes free/minimum internal heap, the largest internal block and
minimum unused application-task stack space, all in bytes. An existing
`sdkconfig` must also receive these settings: changing defaults alone does not
override a previously generated configuration. See the
[first flash evidence](../docs/evidence/s3-flash.json) for actual hardware results.

## Host tests

Run from the repository root:

```sh
sh firmware/tests/run.sh
```

The suite builds actual C modules with warnings as errors, AddressSanitizer and UndefinedBehaviorSanitizer. It covers official RAWv2 values and sentinels, malformed advertisements, negative temperature, wrap/restart/repeated sequences, packet age versus measurement age, UTC/RTC/calendar validity, clock corrections, journal power cuts, full-partition capacity, and actual storage selection/acknowledgement routines. Upload scheduling is exercised over a modeled day at both supported cadences, including retry and backlog deadlines. The actor test does not simulate FreeRTOS task scheduling. Leak detection is disabled in the shell scripts for environments using ptrace; AddressSanitizer's ordinary memory checks remain enabled.

With the pinned ESP-IDF source available and root npm dependencies installed, run the separate setup, wire and ACK suites. These are not included in `run.sh`; they use the real SDK cJSON implementation with host adapters:

```sh
IDF_PATH=/path/to/esp-idf sh firmware/tests/setup.sh
IDF_PATH=/path/to/esp-idf sh firmware/tests/wire.sh
IDF_PATH=/path/to/esp-idf sh firmware/tests/ack.sh
```

The journal tests are independently runnable as `firmware/tests/journal.sh` and `firmware/tests/journal_actor.sh`; [journal details](../docs/journal.md) record the exact fault model and limits. Host tests require no board or Cloudflare credentials. A test executable passing is not a physical power-cut result.

## First-time setup and Wi-Fi repair

1. The owner deploys the gateway and dashboard Workers (plus the optional family Worker), registers a bridge and its permitted sensors, and creates an expiring enrollment credential using the owner enrollment CLI described in [deployment](../docs/deployment.md). Account credentials and notification-provider secrets never belong on the bridge.
2. Flash the generic image, then power the target board. Missing configuration opens a temporary setup network; scan its Wi-Fi QR code on the RLCD, or use the displayed eight-character WPA2 password. The network expires after ten minutes. Once connected, open **http://192.168.4.1**. Automatic captive-portal discovery is not required.
3. Enter cabin Wi-Fi, the deployment's HTTPS gateway endpoint and the enrollment credential. The portal uses a session CSRF token and checks the local AP interface, Host and Origin. Saving commits configuration before restarting; a successful save does not itself mean cloud enrollment succeeded.
4. The board obtains usable UTC, performs certificate-validated HTTPS enrollment and accepts its server-managed assignments/configuration. The device token and redemption identity were generated and saved before the first request, allowing a lost response to be retried without losing the token. Check clock, backend, storage and configuration status on the local health page.

After provisioning, hold **KEY for five seconds** to reopen setup. A Wi-Fi outage does not open the portal. Leave enrollment and endpoint blank to preserve the existing deployment while repairing Wi-Fi. Changing deployments requires explicit enrollment. A short KEY press cycles a large view of each sensor, temperature overview, humidity overview and device status. The default view gives one temperature 70-pixel-high digits and shows the other sensors below it. BOOT retains its hardware recovery role.

After enrollment, the cloud is authoritative for sensor IDs, names/order, interval and configured local thresholds. Accepted configuration is validated completely and committed to NVS before it replaces the current settings. Offline operation uses the last accepted settings. Configuration changes close the preceding partial window and preserve sequence-deduplication state for identities that remain assigned. Cloud enrollment/configuration failures are shown separately from Wi-Fi connectivity.

NVS is not encrypted in this release. Physical access can expose credentials and queued observations. Secure boot/flash-encryption policy requires a later deliberate owner choice; this project never automatically burns eFuses. The journal adapter currently refuses an encrypted queue partition because it uses in-place acknowledgement markers.

For normal USB setup, use `tools/s3-bench.py --port PORT --setup PRIVATE_JSON`.
It validates a bounded private file, sends credentials without recording them,
and schedules a restart after the NVS commit. See the
[USB setup instructions](../docs/provisioning.md#setup-over-usb).

The original NVS-image utility remains available for explicit maintenance:

```sh
python firmware/tools/configure_nvs.py --output /tmp/cabin-private-nvs.bin
```

Its private output must never enter a release or repository. Writing that image to `0x9000` replaces NVS configuration; it is not part of routine application updates. Prefer the USB setup command or temporary portal for normal configuration.

## Operating behavior

The selected cloud default is **300 seconds** for persistence/upload, with explicit 60-second support. Passive BLE scanning and the local ten-second display cadence continue at either interval. In 0.4.4, a successfully drained uploader wakes on new durable journal records instead of waiting another full interval after the previous HTTP response. This prevents transport duration from accumulating as upload phase drift. The idle fallback, startup wait, two-second backlog pacing, failure/authentication backoff and `Retry-After` remain bounded independently. Cloud detection may still lag by a complete collection window plus transport/retry delay and the browser poll. Window extrema preserve briefly sampled temperature/RH excursions, while sums/counts support correctly weighted averaging. The S3 uses a five-minute local measurement-age threshold. Web freshness allows the explicit transport/polling margin documented in [assumptions](../docs/assumptions.md).

Only registered sensors enter the observation journal and historical uploads.
An administrator can request a one-minute scan through the dashboard to select
and name nearby tags without USB or entering IDs. This sends at most 16 temporary
candidate readings to an owner-only preview that expires after five minutes;
it never creates assignments or history. The gateway checks for requests every
30 seconds and reports every five seconds during the scan. A newer configuration
version in the response triggers an early configuration fetch, independently of
the ordinary 300-second history interval.

Unknown or unavailable measurement fields become null with quality flags, not zero. Repeated sequence values update packet reception without making a frozen measurement fresh. The short recent-sequence filter handles reordered repeats and wrap; a restart repeating the immediately previous sequence remains ambiguous until progression resumes. An RLCD discovery picker and capacity beyond five tags are deferred.

The RLCD overview identifies stale, unknown, questionable and locally out-of-threshold readings. Local threshold warnings use the latest fresh observed value immediately; they are independent of cloud notification delivery and do not implement a cloud rule's dwell/hysteresis state machine. Environmental thresholds are inactive until the owner configures them. Health distinguishes Wi-Fi connection from the last accepted backend contact and displays clock quality, battery millivolts where available, unsent records, volatile ingress, persistent loss and quarantine. It does not invent battery percentage. The display and setup portal use Finnish. The original bitmap font now supports Ä/Ö/Å, degree signs and decimal commas. Sensor names accept printable ASCII and ÄÖÅäöå, up to 24 characters (48 UTF-8 bytes); other Unicode glyphs remain unsupported. No heating control or acoustic alarm is enabled.

## Time and RTC provenance

Persisted timestamps and the RTC use UTC. Monotonic time drives intervals, freshness, debounce and retry schedules. A boot UUID accompanies each record. On startup, RTC time is used only when the calendar/oscillator state validates and NVS records that this firmware previously wrote a network-derived UTC value. Vendor demo dates are not promoted to trustworthy time. The firmware does not reset the RTC to a fixed date at every boot.

SNTP supplies a new anchor and schedules an RTC write. The NVS provenance flag is cleared before writing the RTC and restored only after success, so an interrupted update is not trusted on the next boot. Invalid calendars, oscillator-stop state, significant corrections and quality transitions prevent affected windows from acquiring misleading wall timestamps. Pre-anchor records remain time-unknown with boot identity and monotonic offsets; later upload never replaces observation time with receipt time.

The pure time module supports explicitly bounded reconstruction, but ordinary SNTP supplies no measured uncertainty bound. The application therefore does **not** enable retrospective reconstruction on that basis. Record timestamps/IDs are immutable after creation. TLS waits for plausible projected UTC and always checks certificates. SNTP itself is not authenticated. RTC drift, backup-battery behavior and calendar persistence still require physical tests.

## Storage, retries and failure reporting

The journal commits each versioned/checksummed record before counting it as stored. Explicit server acknowledgements are durable; lost responses cause safe retransmission of the same observation identity. Rejected records move to a separate persistent quarantine rather than blocking subsequent valid history. The ring holds 22,716 records: logical sizing is 75.72 hours for five tags at one minute, 15.775 days for five tags at five minutes, or 19.71875 days for four tags at five minutes. The host test actually retains 21,600 records across reopen, covering the stricter 72-hour one-minute target.

When the ring is full, its oldest nine-record sector is reclaimed as a last resort. Each pending record lost is counted in a durable checkpoint **before** erase. Acknowledged/quarantined records are excluded from that loss count. Interrupted appends consume slots until normal reuse and have a visible diagnostic; repeated cuts reduce effective capacity. Quarantine holds at most 18 payload/reason copies, with a separate persistent eviction counter. Committed corruption fails closed without formatting. See [journal format and recovery](../docs/journal.md) for exact metadata/erase ordering and flash-wear arithmetic.

Acquisition has a 32-packet queue; packet loss flags coverage. Completed windows have 20 ingress slots plus one retained by the storage actor. Maximum pre-commit exposure is the open windows plus those 21 completed records. If storage fails, local acquisition/display continue, the actor retries I/O reopen no more than once every 30 seconds, and a full ingress queue drops/counts new windows. That not-yet-checkpointed loss count remains volatile while flash is unavailable. Confirmed corruption stops automatic mutation. A restart can therefore still lose observations that never reached a successful append.

After reconnect, the uploader requests a fresh partial window and selects each sensor's newest window containing a valid measurement ahead of bounded historical batches. An empty reconnect window therefore cannot hide a still-fresh preceding measurement. Empty windows retain their original contents and drain in history order. Old history cannot become new evidence merely because it was just uploaded. The actor examines at most 256 newest pending records for fresh selection, then fills a ten-record batch from oldest history; old assignments still drain for explicit server acceptance/rejection. Extra recovery snapshots are limited to once per minute, so repeated backend failure can consume more storage than the nominal five-minute capacity table.

Retries use exponential backoff and jitter, separate authentication/throttling/quota/rejection states, and honor accepted `Retry-After`. A 200/207 alone does not release any record. Backend contact age remains visible. The 45-second panic watchdog covers startup, acquisition, display, maintenance, storage, USB diagnostics and the uploader, plus configured idle tasks. HTTPS operations have bounded timeouts and the uploader feeds the watchdog between them. Actual flash stalls, TLS/Wi-Fi failure interaction and radio coverage need target testing.

## Generic binary flashing and recovery

`idf.py build` produces the generic bootloader, partition table, OTA metadata,
application and flashing arguments. Full flashing is for first installation or
deliberate hardware recovery; it resets OTA selection metadata. Identify the
actual target and follow the [USB bench procedure](../docs/s3-bench.md#2-first-installation-or-deliberate-recovery).
The running unattended installation uses authenticated OTA for routine updates.

To prepare a package without touching hardware, run from the repository root
with the pinned SDK active:

```sh
python firmware/tools/package_preview.py \
  --build-dir firmware/build \
  --sdk-root "$IDF_PATH" \
  --output .local/firmware-preview
```

The output directory must be absent or empty. Packaging validates the pinned SDK/offsets and includes checksums, flashing arguments and retained third-party licenses/notices. It copies only an explicit allowlist of generic binaries and excludes private NVS images. The archive is named from the built project version, for example `cabin-monitor-0.4.3.zip`; package existence is not hardware acceptance. Identical inputs produce identical archive bytes.

Expected offsets are `0x0` bootloader, `0x8000` partition table, `0xf000` OTA metadata and `0x20000` application; generated arguments are the authority. For programming recovery follow the vendor's BOOT/power/reset procedure and identify the new serial port. Do not use `erase-flash` routinely: it destroys configuration and queued history. Preserve a raw partition image before investigating corruption. The full `flash_args` set is for first installation or deliberate recovery: it replaces the partition table and OTA metadata. Use authenticated OTA for routine updates of the running installation. Do not blindly write application slot 0 or reset OTA metadata on an already provisioned bridge. The recorded cold start passed; battery depletion, RTC backup and the ongoing soak retain their own acceptance requirements.

Recovery never closes a window shorter than 60 seconds solely for upload. If a normal window closed more recently, that completed window is the fresh snapshot. This avoids doubling the one-minute profile’s journal write rate during repeated backend failures. Explicit configuration changes can still close shorter windows.

## Local operation before Cloudflare setup

Choose **Local only** in first-boot setup, or issue the explicit `LOCAL` command
through the physically attached USB console. No Wi-Fi credentials or cloud
account are required. Local mode keeps selected IDs/names in NVS and displays
new measurements, ages and stale states. It records no cloud history; this
prevents later enrollment from attributing anonymous local records to another
gateway. The existing journal is not erased or uploaded in local mode.

The USB reception tool in [s3-bench.md](../docs/s3-bench.md) starts temporary
discovery (at most 300 seconds and 16 candidate tags), then registers only
explicitly selected IDs. USB discovery alone never registers or uploads neighbors;
cloud preview reports require a separate authenticated administrator request.
`READINGS` reports receiver packet counts, valid measurement progression counts,
latest/range RSSI and separate packet/measurement ages since registration or
boot. Counters saturate at UINT32_MAX rather than wrap. `STATUS` reports queue,
clock, reset and memory diagnostics without credentials or setup passwords.
The console accepts bounded commands and uses the pinned SDK USB driver/VFS;
USB transport and real tag reception have been observed; long-term radio coverage remains a field measurement.

Moving local mode to the cloud requires an explicit USB or setup-portal enrollment.
Local sensor assignments stay active during pending enrollment; the accepted
server configuration becomes authoritative. Existing cloud identities cannot
be overwritten with `LOCAL` or the local registration commands.

The installed 0.4.3 package is retained privately at `.local/firmware-unattended-0.4.3/`; it is absent from Git. Finnish layouts are rendered by `sh firmware/tests/views.sh` for 0–5 sensors, including stale/missing values and layout bounds. The owner confirmed the large physical readings and short-KEY cycling; see the dated validation evidence.

## Stage an OTA release

Use the same signing key as the installed bridge and a new version in both `main/version.h` and `CMakeLists.txt`. Build and validate before staging:

```sh
# From the repository root, using the pinned ESP-IDF Python environment:
python tools/prepare-firmware-release.py
```

The helper verifies signature, target, size and image identity, then keeps up to three releases in `packages/backend/firmware-releases.json` and copies immutable binaries into ignored `.local/ota-assets/firmware/`. Published versions cannot be rebuilt with different contents. All retained catalog assets must exist and match their hashes; restore those exact files from the private release archive when working from a fresh clone. Git metadata alone cannot reconstruct the production signing key or signed binaries.

For a new independent deployment with its own signing key, explicitly establish its own release catalog before staging; do not advertise this installation's metadata without the matching binaries. Existing deployments retain their catalog and original assets. The helper only prepares files. Building/deploying Workers and requesting an OTA are separate authorized operations described in [deployment](../docs/deployment.md#firmware-assets-and-existing-installations). Keep the private key and provisioned NVS out of every release package.
