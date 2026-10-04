# Repository instructions for coding agents

## Orient before changing anything

Read [README.md](README.md) and [STATUS.md](STATUS.md), then the relevant subsystem document. This repository is intended for agent-assisted maintenance. Keep source, commands, documentation and evidence consistent; do not infer current deployment state from an old artifact or conversation.

The Waveshare S3 is **unattended on an external power supply** for the field test begun 4 October 2026. USB access is not available by default. Use local simulation for normal development. Deployments, remote database mutations, OTA requests, provisioning and fault injection must be within the user's current authorized task; existing authorization applies without redundant confirmation. Do not restart or update the field unit merely to validate documentation or a local change.

## Where things live

| Path                        | Responsibility                                                                    |
| --------------------------- | --------------------------------------------------------------------------------- |
| `apps/dashboard/src/`       | Finnish Svelte UI shared by owner and family views                                |
| `apps/dashboard/worker/`    | Access JWT/site-role boundary and owner APIs                                      |
| `apps/family/worker/`       | Owner-enabled public read-only boundary                                           |
| `apps/gateway-api/src/`     | Device-token API and bounded scheduled maintenance                                |
| `packages/backend/`         | D1 ingestion, history/retention, enrollment, discovery, health and OTA jobs       |
| `packages/contracts/`       | Zod schemas and synthetic protocol fixtures                                       |
| `migrations/`               | Ordered D1 migrations, currently 0001–0007                                        |
| `firmware/main/`            | ESP-IDF task orchestration, storage actor, setup, display views and OTA           |
| `firmware/components/`      | Portable core/clock/journal/discovery and isolated board support                  |
| `tests/`, `firmware/tests/` | Worker/browser tests and C host fault models                                      |
| `tools/`                    | Local harness, provisioning, evidence and packaging utilities                     |
| `docs/evidence/`            | Sanitized, dated results; historical results remain historical                    |
| `.local/`                   | Ignored credentials, generated configs, private logs, backups and build artifacts |

## Working rules

- Preserve the user's edits and live sensor assignments. Read the working tree before editing. Keep changes focused and report what changed, what ran and what remains unverified.
- Prefer `rg` for discovery. Run independent read-only checks together, but serialize shared build directories, staging, migrations and device operations. Never run two serial clients against one board.
- Follow `package-lock.json` and `firmware/SDK_VERSION`. Do not casually update dependencies, Worker compatibility dates, schema versions or the toolchain while fixing another issue.
- Product UI is Finnish, compact, square-cornered and primarily black/white/grey with one accent. The public view must not reveal the private site name, hardware identities, diagnostics or owner operations. Preserve accessible labels, chart gaps and multi-sensor comparison.
- Preserve actual measurement time separately from receipt/contact time. Duplicates and old uploads cannot make a sensor fresh. Unknown clock data must not acquire invented timestamps.
- Observation IDs/content are immutable. Only explicit acknowledgements remove queued data. Schema/retention changes must preserve transactional summaries, latest readings, replay receipts and the five-year hourly/ten-year daily horizons.
- Keep authentication on every private response, including assets. Mutations require administrator/site authorization, same Origin and `X-Cabin-Request: 1`. Device APIs use individual gateway tokens; family access is read-only and owner-configurable.
- Add a new migration for schema evolution; do not rewrite migrations already deployed. Rehearse with a private snapshot and bounded operations before an authorized production change.
- Treat the OTA catalog and matching binaries as one release. Increment `firmware/main/version.h` and `firmware/CMakeLists.txt` together; never rebuild a published version under a different hash or replace the production signing key. Preserve rollback-compatible configuration/journal formats.

## Validation by change

Run the relevant checks, expanding when failures or wider changes justify it. See [CONTRIBUTING.md](CONTRIBUTING.md) for commands and [docs/validation.md](docs/validation.md) for past evidence.

- Documentation: verify file links, command/option names and factual claims against source/evidence; run `npm run format:check`. Do not deploy to validate prose.
- Shared TypeScript/Worker code: `npm run typecheck`, `npm test`, `npm run build`; use focused tests while iterating. Auth, ingestion, history, cleanup and migration changes need meaningful regression coverage.
- Svelte/UI: typecheck/build and relevant Playwright cases, including phone width and family access. `npm run test:browser` starts the local harness; stop unrelated processes on ports 8787–8790 first.
- Python/provisioning: `python3 tools/test_tools.py` and/or `python3 tools/test_s3_bench.py`.
- Firmware: `npm run test:firmware`; for setup/wire/ACK changes, use `IDF_PATH` with the pinned SDK and run the corresponding `firmware/tests/{setup,wire,ack}.sh`. Build the exact ESP32-S3 target for runtime changes. Host tests do not prove FreeRTOS timing or physical recovery.
- Dependencies/packaging: `npm run licenses`, applicable builds and packaging validation. No private NVS, signing key or real inventory may enter an artifact.

Use the environment's normal approval mechanism if a required local socket, USB or Git write is sandboxed. A tool-permission failure is not an application test failure; record the distinction. Do not weaken authentication, test assertions or sandbox protections to make a command pass.

## Credentials and Git

Never commit or print live tokens, passwords, JWTs/cookies, private keys, private NVS/flash dumps, real inventories or database exports. Keep raw reports under `.local/` with restrictive permissions. Do not print an entire private setup file merely to obtain one harmless field. URLs with credentials and presigned backup links are secrets too.

`.gitignore` protects `.local/`, agent/cloud credential directories, environment files, keys, databases, logs and generated binaries. It is not a content scanner. Before committing, inspect staged paths/diff and scan the actual index, for example with Gitleaks:

```sh
git diff --cached --check
gitleaks git --pre-commit --staged --redact --no-banner
```

Use the scanner installed in the environment; do not commit its binary or reports. Review findings individually. Do not suppress whole directories or all token rules to hide a live credential. Templates must contain obvious placeholders; fixture credentials must remain synthetic. A local commit does not imply permission to push, publish or deploy.

## Handoff and evidence

Update the relevant guide and `STATUS.md` when behavior or verified readiness changes. Record date, version/hash, environment, command, result and practical limits in sanitized evidence. Preserve earlier measurements as dated history. A field-test milestone is complete only after its time has elapsed and the data has been reviewed; starting a test is not passing it.
