# Cabin Monitor

[![Checks](https://github.com/akkauppi/cabin-monitor/actions/workflows/ci.yml/badge.svg)](https://github.com/akkauppi/cabin-monitor/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

RuuviTag temperature and humidity monitoring with a Waveshare **ESP32-S3-RLCD-4.2**, a readable local display, and a Finnish web dashboard. Three Cloudflare Workers share one D1 database: a device API, an Access-protected owner/viewer dashboard, and an optional public read-only family view.

[Source and issues](https://github.com/akkauppi/cabin-monitor) · [Contributing](CONTRIBUTING.md) · [Security reporting](SECURITY.md) · [Documentation](#documentation)

**Current deployment: firmware 0.4.4, four sensors, unattended field test in progress.** The test began on 4 October 2026 after verified watchdog recovery, Wi-Fi recovery, signed OTA/rollback and a battery-disconnected power cycle. An authorized OTA update that evening corrected accumulating upload delay. Long-term reliability is still being measured. [Current status](STATUS.md) and [unattended test notes](docs/unattended-test.md) distinguish passed checks from outstanding work.

The system provides:

- Continuous BLE reception, large Finnish readings and KEY-controlled display pages.
- Five-minute cloud observations by default, a durable offline journal and automatic reconnect/restart recovery.
- Sensor discovery and naming from a phone or computer, without USB or manually entered IDs.
- Multi-sensor temperature/humidity history with recorded hourly and daily minima, maxima and weighted means.
- Thirty days of detailed history, at least five years of hourly and ten years of daily summaries; owner-controlled detail cleanup. Five-sensor capacity is measured in the [retention guide](docs/history-storage.md).
- Configurable family viewing without sign-in, home-screen installation, owner health/outage history and authenticated signed firmware updates.

Alerts are **dashboard-only**. [Web Push is planned](docs/web-push-plan.md), with hysteresis, sustained trigger/recovery evidence and invitation-based phone enrollment; it is not implemented or enabled. Email, Telegram, heating control, floor plans and history export are not implemented. This is supplementary monitoring, not certified frost protection.

## Local development

Start with [AGENTS.md](AGENTS.md) for agent work and [CONTRIBUTING.md](CONTRIBUTING.md) for the change workflow. Node.js 22.12+ is required; CI uses 24.15.0. Python 3.12+, a C compiler and the pinned ESP-IDF environment are needed for the relevant firmware/tool checks. Local web development needs no Cloudflare account, real sensor, production credential or signing key.

```sh
npm ci
npm run build
npm run dev
```

In another terminal:

```sh
npm run simulate
```

| Local address           | Purpose                                     |
| ----------------------- | ------------------------------------------- |
| <http://127.0.0.1:8787> | Authenticated viewer                        |
| <http://127.0.0.1:8789> | Owner controls                              |
| <http://127.0.0.1:8790> | Family view when enabled by the local owner |
| <http://127.0.0.1:8788> | Machine API                                 |

The loopback harness uses real Worker authentication with synthetic signed identities and five simulated sensors. Its D1 database resets on restart. Tokens and generated fixtures stay under ignored `.local/`. The harness supplies no production authentication bypass and must stay on loopback. Local OTA downloads require separately staged release assets.

Useful failure scenarios:

```sh
npm run simulate -- --scenario duplicate --windows 3
npm run simulate -- --scenario backfill --windows 10
npm run simulate -- --scenario malformed
```

## Validate a change

Run the checks relevant to the change; [CONTRIBUTING.md](CONTRIBUTING.md) maps them to each subsystem. A full application check is:

```sh
npm run typecheck
npm test
python3 tools/test_tools.py
python3 tools/test_s3_bench.py
npm run build
npx playwright install chromium
npm run test:browser
npm run licenses
npm run format:check
```

Run `npm run test:firmware` for firmware host logic, plus the SDK-dependent setup, wire and ACK suites described in [firmware/README.md](firmware/README.md). Browser tests start a local server; stop an unrelated development server first. [Validation](docs/validation.md) records executed checks rather than treating available commands as passing results.

## Documentation

| Task                                    | Start here                                                                                                                                              |
| --------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Work as an agent                        | [Repository instructions](AGENTS.md), [current status](STATUS.md)                                                                                       |
| Use the dashboard and device            | [Finnish family/owner guide](docs/family-test.md)                                                                                                       |
| Understand data flow and authentication | [Architecture](docs/architecture.md), [protocol](docs/protocol.md), [OpenAPI](docs/openapi.yaml)                                                        |
| Configure a new installation            | [Cloudflare walkthrough](docs/cloudflare-setup.md), [deployment](docs/deployment.md), [provisioning](docs/provisioning.md)                              |
| Build, sign or recover firmware         | [Firmware](firmware/README.md), [hardware](docs/hardware.md), [USB bench](docs/s3-bench.md)                                                             |
| Maintain the running system             | [Unattended operation](docs/unattended-test.md), [retention](docs/history-storage.md), [backup/restore](docs/deployment.md#backup-and-separate-restore) |
| Review the planned notification system  | [Web Push design and implementation plan](docs/web-push-plan.md)                                                                                        |
| Review integrity and evidence           | [Journal](docs/journal.md), [clock](docs/time.md), [validation](docs/validation.md), [source pins](docs/source-lock.md)                                 |

The existing bridge is unattended. A source change or local build does not authorize deploying, rebooting or updating it. Continue within the user's requested scope; routine development uses local simulation.

## Credentials and licensing

Keep deployment configuration, tokens, signing keys, raw logs, device inventories and backups in ignored private storage. The repository contains templates and synthetic fixtures; a clone does not contain the private deployment or signed release binaries. Read [SECURITY.md](SECURITY.md) before staging or publishing.

Original code is [MIT licensed](LICENSE), copyright © 2026 [Antti](https://github.com/akkauppi). Vendored and adapted components retain their own licenses and attribution, listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Git commits do not deploy this installation.
