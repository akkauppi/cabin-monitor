# Contributing

Begin with [AGENTS.md](AGENTS.md), [README.md](README.md) and [current status](STATUS.md). The same workflow applies to human and agent changes. The live bridge is unattended; normal development uses the loopback simulator and synthetic data.

## Change workflow

1. Inspect the working tree and implementation before editing. Identify the affected contract, persistence behavior and user-facing guide.
2. Make the smallest complete change. Keep board-specific code isolated and portable C modules host-testable. Preserve existing edits, user configuration and data.
3. Add regression coverage when behavior warrants it, especially for authentication, immutable IDs, acknowledgements, clocks, freshness, retention and OTA rollback. Avoid tests that merely duplicate implementation.
4. Run applicable checks below. Distinguish host models, local Workers/D1, target compilation and physical measurements.
5. Update documentation and dated evidence where behavior or readiness changed. Inspect and scan the staged files before committing; use a concrete commit description.

## Commands from the repository root

| Change                         | Validation                                                                                                                                |
| ------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------------- |
| Documentation                  | Check local links and documented options; `npm run format:check`                                                                          |
| TypeScript/backend             | `npm run typecheck`; `npm test`; `npm run build`                                                                                          |
| Focused backend iteration      | `npm run test:backend`, or `node --test --import tsx tests/backend-provisioning.test.ts`                                                  |
| Dashboard                      | Typecheck/build; `npm run test:browser` (install Chromium with `npx playwright install chromium` once)                                    |
| Provisioning/backup tools      | `python3 tools/test_tools.py`                                                                                                             |
| USB host tool                  | `python3 tools/test_s3_bench.py`                                                                                                          |
| Portable firmware              | `npm run test:firmware`                                                                                                                   |
| SDK-dependent firmware logic   | `IDF_PATH=/path/to/pinned/esp-idf sh firmware/tests/setup.sh`, `wire.sh`, `ack.sh` as applicable                                          |
| Target firmware                | Pinned ESP-IDF build and signing procedure in [firmware/README.md](firmware/README.md)                                                    |
| Dependencies/release packaging | `npm run licenses`; relevant builds and package allowlist/checksums                                                                       |
| Capacity/policy                | `npm run capacity -- --help`; `npm run capacity:retained -- --interval 300`; repeat with `--interval 60` when changing supported capacity |

`npm test` includes backend/provisioning and calendar/freshness tests, including health/update cases. `npm run test:firmware` excludes the separate SDK-dependent setup/wire/ACK suites. Browser tests run a local server and may reuse a running one outside CI; stop unrelated servers on ports 8787–8790 so tests use the intended code. Full retained-capacity measurements are substantial jobs, not required for every edit.

## Data, deployment and releases

Use exact lockfile/toolchain versions. Add migrations without rewriting deployed ones; keep protocol/schema/fixtures/OpenAPI aligned. Any change to observation aggregation or cleanup must protect atomic summaries, current readings and replay behavior. Existing sites retain five-year hourly and ten-year daily data.

Cloud deployment, remote SQL, OTA, flashing and external notifications must belong to the user's authorized task. A local commit/build does not trigger them. The optional GitHub deployment scaffold needs the additional artifact/family steps described in [deployment](docs/deployment.md); do not treat it as a tested production release path.

Never commit private cabin information, credentials or raw production backups. Keep synthetic fixtures identifiable, review `.gitignore`, inspect staged paths and run a redacted secret scan as described in [AGENTS.md](AGENTS.md). Preserve third-party licenses and record copied/modified dependencies in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The project serves independent deployments rather than a public SaaS. Original
code is [MIT licensed](LICENSE). Contributions to original code use the same
license; preserve the separate terms and notices of third-party material.
Use [issues](https://github.com/akkauppi/cabin-monitor/issues) for reproducible
bugs and feature proposals, and the [private security channel](SECURITY.md) for
vulnerabilities. Pull requests should describe the concrete behavior change,
relevant validation and any deployment or migration impact. New hosted services,
boards, notification providers or billing commitments require an actual product
need and user authorization.
