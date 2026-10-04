# Provisioning and Wi-Fi repair

This is the implemented setup flow for the Waveshare ESP32-S3-RLCD-4.2. The display QR, Android Wi-Fi association/DHCP and setup timeout have been observed on hardware. The first browser attempt exposed a dual-stack socket validation bug; its correction is host-tested. See [STATUS.md](../STATUS.md) for current USB and cloud enrollment results and [validation.md](validation.md) for remaining acceptance gates.

## Setup over USB

A physically connected owner can configure Wi-Fi and cloud enrollment without
joining the temporary AP. Prepare a private JSON file under ignored `.local/`
with exactly these five string fields:

```json
{
  "mode": "cloud",
  "ssid": "Your Wi-Fi name",
  "password": "",
  "endpoint": "https://your-gateway.workers.dev",
  "enrollment": "REPLACE_WITH_THE_43_CHARACTER_CREDENTIAL"
}
```

An empty password selects an open network. First cloud setup requires the
owner-created, unexpired enrollment credential described below. For Wi-Fi
repair, leave both `endpoint` and `enrollment` empty to retain the existing
gateway identity and endpoint. Local mode uses `"mode": "local"` and empty
endpoint/enrollment fields. The same validation and identity protections apply
to USB and the browser form; HTTP still requires its session CSRF token.

```sh
chmod 600 .local/s3-setup.json
python tools/s3-bench.py --port "$CABIN_SERIAL_PORT" --setup .local/s3-setup.json
```

The firmware commits settings and device-generated credentials before restarting.
After it reconnects, run a separate status check and verify `wifi_connected`,
`cloud_enrolled` and backend health. A save acknowledgement alone does not prove
network connectivity. The client records only `SETUP [redacted]`, never the JSON
body, and does not retry a lost acknowledgement automatically. Check status
before deliberately retrying. The USB command is serialized with portal/cloud
saves, so a concurrent response cannot overwrite it before restart.

## Local operation without a cloud account

The setup page offers **Paikallinen käyttö (ei pilvipalvelua)**. This is an explicit saved operating mode, not a failed cloud enrollment. Leave the gateway URL and enrollment credential empty. The cabin Wi-Fi name/password may also both be empty; BLE reception and the local display do not need Internet. Entering Wi-Fi allows network time synchronization when that network provides Internet access. Sensor registrations must still be made explicitly with the owner's physically connected USB receiver utility; selecting this mode does not automatically register nearby tags.

Local-only mode retains registered IDs, names and thresholds in NVS and shows live readings and freshness. It creates no upload journal or historical archive. The browser dashboard and dashboard-only health alerts require a cloud deployment; external notifications are not implemented. The current registered-sensor limit is five, with four intended for this installation. Rebooting a configured local receiver does not automatically reopen its setup access point.

To add a cloud deployment later, physically reopen setup and choose **Pilvipalvelun käyttöönotto**, then supply cabin Wi-Fi, the new machine-facing HTTPS URL and an owner-created enrollment credential. The locally registered sensor list stays visible during pending enrollment, but collection is not journaled until the cloud gateway identity has been accepted. The server's accepted configuration then becomes the sensor-assignment authority and can replace that list. Assign the same intended sensors in the owner dashboard. An already cloud-configured bridge cannot switch back to local-only through this portal, because existing queued history must first be handled deliberately.

An explicit USB local-configuration write is serialized with portal saving. It commits the new configuration before applying it, closes any active setup session and refuses to overwrite a pending or accepted cloud identity. This is a physical-owner facility, not a network API.

## Owner preparation for cloud operation

Deploy the separate machine-facing gateway Worker and Access-protected dashboard following [deployment.md](deployment.md). Apply all migrations, create the site, and prepare one new registration per bridge. The enrollment helper writes private files locally; it does not change Cloudflare:

```sh
node tools/enrollment.mjs --site-id site-demo --gateway-id bridge-2
```

Review `.local/enrollment-bridge-2/enrollment.sql`, then apply it to the intended deployment as an explicit owner operation. For the generated Cloudflare configuration:

```sh
npx wrangler d1 execute cabin-monitor --remote \
  --config .local/cloud/gateway-api.wrangler.json \
  --file .local/enrollment-bridge-2/enrollment.sql
```

Use `--local` for a local-runtime rehearsal. A fresh gateway ID and existing site are required. Give the person at the cabin the gateway HTTPS URL and the private credential from `enrollment-token`, which expires after 30 minutes by default. Do not use the human dashboard URL, a Cloudflare account credential or an Access login token. The firmware never needs Cloudflare management privileges.

Once the bridge is enrolled and online, open its **Asetukset** panel in the
private dashboard on your phone or computer. Select **Etsi lähellä olevat anturit**. The
bridge scans for one minute and shows nearby tags with temperature, humidity and
signal strength. Choose **Lisää tämä anturi**, enter a room name, then **Tallenna asetukset**. No USB connection or manually entered tag ID is needed. To tell
similar tags apart, warm one in your hand while the scan is running.

Results expire five minutes after the request; run another scan if needed.
Finding a tag does not register it. Only your saved selections become monitored
sensors. Zero registered sensors is valid while configuring a new bridge; five
sensors across the site is the tested ceiling, with four configured in the current installation. Names,
ordering, warnings and the 60/300-second profile come from the dashboard after
enrollment. Five minutes remains the default; update interval and warning
settings are optional, collapsed sections of the editor.

## At the board

1. Flash the generic firmware using [deployment.md](deployment.md), then power it. Without valid saved configuration, the screen shows a temporary network named `CABIN-XXXXXXXX`, a Wi-Fi QR code and a fresh eight-character password. The fallback password uses uppercase letters and digits, excluding `0`, `O`, `1` and `I`.
2. Scan the QR code with the phone's camera and accept joining the network. No password typing is needed on phones that support Wi-Fi QR codes. Alternatively, join the displayed network and enter its eight-character password. Keep the phone on this network if it warns that Internet is unavailable.
3. Open **http://192.168.4.1** in the phone's browser. The QR code joins Wi-Fi; it does not open the setup page. Automatic captive-portal discovery is not implemented. The explicit address works without a public DNS service.
4. Choose **Paikallinen käyttö (ei pilvipalvelua)** or **Pilvipalvelun käyttöönotto**. For cloud enrollment, enter the cabin Wi-Fi name/password, the gateway Worker's HTTPS URL, and the enrollment credential. Empty cabin Wi-Fi password with a named network means an intentionally open cabin network; the temporary setup network always uses WPA2.
5. Save. The bridge commits its selected mode and configuration to NVS and restarts. For cloud mode, a saved-settings message is not yet successful enrollment. Check the bridge's Wi-Fi/backend diagnostics and its appearance in the owner dashboard.

The setup AP closes after ten minutes. To reopen it after provisioning, hold the ordinary **KEY** button for five seconds. This generates new session credentials and a matching QR code; it does not use or alter the BOOT recovery button. A Wi-Fi outage never opens setup. Rebooting a configured bridge also leaves setup closed.

The setup operation briefly stops/restarts Wi-Fi to install fresh WPA2 credentials before enabling the AP. Bluetooth scanning pauses for the requested/open setup session and resumes when it closes; the screen labels this pause. Existing readings can become stale during setup. Station reconnect attempts also wait until setup closes. This gives the shared radio to the phone: Espressif documents unstable SoftAP connection performance alongside BLE scanning on the S3. Normal station Wi-Fi and BLE collection still run together. Phone association, DHCP, portal access and automatic scan resumption require target tests; a visible network alone does not prove that joining works. [ESP-IDF coexistence table](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32s3/api-guides/coexist.html)

## Repair and enrollment response loss

For Wi-Fi repair, physically reopen setup and enter the new cabin SSID/password. Keep the saved operating mode and leave endpoint and enrollment blank. Existing device credentials, pending redemption proof, sensor assignments and cached thresholds are preserved. The endpoint is locked after initial cloud configuration. An enrolled gateway cannot use this portal to enroll as a different gateway, even at the same endpoint, because that could misroute queued history. Deployment migration between cloud instances and automated token rotation remain later work; manual owner credential replacement is documented in [protocol.md](protocol.md).

Before the first enrollment request, the board generates its own independent 256-bit bearer token and 128-bit redemption ID, and stores them with the pending owner-issued credential. Retries reuse those saved values. If the server commits enrollment but the HTTP response is lost, the same proof retrieves the registered identity/configuration without creating a second gateway. The token is already on the device, so there is no newly issued secret in a response to lose. After accepted configuration has been persisted, the enrollment secret is cleared from the saved configuration. The [protocol](protocol.md#enrollment-and-configuration) defines expiry, revocation and concurrent-redemption behavior.

An expired, never-redeemed pending credential can be replaced through physical setup while no gateway identity has been accepted. Do not replace a pending credential merely because a response was lost; leave it blank so the existing proof can recover. Re-entering the identical pending credential also preserves that proof; only a different pending credential generates a new device token and redemption ID. The current enrollment helper creates new gateway registrations rather than rotating existing ones. If an enrollment was revoked or a token rotated, the owner must resolve that state deliberately.

Cloud configuration is versioned and cached through NVS before use. Site and gateway identities are pinned; changes are rejected. Older versions are rejected, and repeated versions must contain identical server-controlled values. Cloud configuration saves are blocked while physical setup is requested, active or saving, so an in-flight response cannot overwrite newly entered Wi-Fi settings before reboot. The next ordinary configuration poll reconciles cloud changes after setup closes.

## Security and limits

The portal uses the AP interface at `192.168.4.1`; accepted sockets bind to that interface and reject other local/peer address combinations. Requests require the exact setup Host. Mutations additionally require the same HTTP Origin, JSON content type and a random per-session CSRF value. Cross-site fetch requests are rejected. The 2 KiB form limit, JSON nesting limit of eight, bounded socket reads, two-client limit and ten-minute lifetime constrain resource use. The page uses a nonce-based script policy, no external assets, no credential prefilling and no private response caching. Its source contains no instance credentials.

The USB-oriented default explicitly selects `WIFI_PS_NONE` (no modem sleep); battery endurance is unmeasured. Session secrets are generated with Wi-Fi RF already running, using the pinned SDK's documented hardware entropy conditions. [ESP-IDF v5.5.2 random-number documentation](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32s3/api-reference/system/random.html) explains why RF-off `esp_random()` output alone is insufficient for that claim. The [Wi-Fi API](https://docs.espressif.com/projects/esp-idf/en/v5.5.2/esp32s3/api-reference/network/esp_wifi.html) requires an enabled interface for its configuration; this is why setup configures APSTA while stopped before starting the secured radio. AP credentials are uppercase to match the current monochrome font exactly.

Local setup HTTP is protected by the temporary Wi-Fi password and physical access; it does not have a browser-trusted TLS certificate. Device-to-cloud traffic uses validated HTTPS. Wi-Fi credentials, device bearer token and pending enrollment are stored through ESP-IDF NVS; flash/NVS encryption and secure boot are not automatically enabled, and no irreversible eFuses are burned. Someone with physical flash access may extract those secrets. Do not put screenshots containing a setup password, private NVS files or enrollment credentials in the public repository.

A socket/interface runtime test is still required on the actual ESP32. Host form tests do not prove that the hardware firewall boundary, radio mode changes or HTTP lifecycle work on a board.

## Software verification

With the pinned SDK available:

```sh
IDF_PATH=/tmp/cabin-sdk/esp-idf-v5.5.2 sh firmware/tests/setup.sh
```

The test uses the real form parser, configuration parser/save/load/accept functions and pinned cJSON, with an explicitly modeled NVS store. AddressSanitizer, UndefinedBehaviorSanitizer and compiler warnings treated as errors cover oversized/malformed/repeated fields, CSRF, HTTPS/credential format, endpoint/gateway/site pinning, profile validation, five-sensor bounds, same-version conflicts, excessive JSON nesting, local-cache compatibility, unterminated inputs, pending response-loss proof and failed-commit error propagation. It also covers local-only persistence for four registered sensors, optional Wi-Fi, rejection of cloud identity/credential fields in local-only configuration, strict mode types, preservation of local registrations through explicit cloud enrollment, and rejection of the reverse portal transition. The modeled store is not an ESP flash power-interruption test. AP authentication, interface rejection, Origin checks in the live server, screen legibility, phone behavior, timeout, USB/session concurrency and reboot remain bench tests.
