# Source and dependency review record

Source pins reviewed 2026-10-02; D1 limits/pricing, Workers limits and Access
session duration rechecked 2026-10-04; selected npm security fixes reviewed
2026-10-05. Other documentation retains its original review date; links are
not a claim that Cloudflare's service is pinned. npm exact versions and integrity
hashes are in `package.json` and `package-lock.json`. Installed package license
metadata is audited by `npm run licenses`; actual license files must accompany
redistributed dependencies. Hardware source commit and ESP-IDF version are in
[hardware.md](hardware.md).

`tools/license-review.json` records exact version, tarball integrity and registry
source for optional platform packages and the narrowly scoped build-tool license
exceptions described in [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).
Runtime code retains the permissive dependency policy. Owner-selected operating
targets are four initial sensors (1–5 supported), five-minute online observations,
30 days of detail and hourly history
thereafter; the protocol and capacity script support the one-minute comparison.
Migrations 0005–0007 implement aggregation, retention and bounded diagnostics.
[History storage](history-storage.md) and [unattended operation](unattended-test.md)
record their current policy and measured evidence.

The 5 October security update keeps Wrangler 4.116.0 and Miniflare
4.20260730.0 pinned. Scoped npm overrides select Miniflare's **Undici 7.29.1**
and **Sharp 0.35.4**, including Sharp's patched native image libraries. These
versions address the three reported high-severity advisories:
[Undici TLS options](https://github.com/nodejs/undici/security/advisories/GHSA-w293-vg96-wgc3),
[Undici private-cache parsing](https://github.com/nodejs/undici/security/advisories/GHSA-4cwx-7wf7-3272)
and [Sharp/libheif](https://github.com/lovell/sharp/security/advisories/GHSA-rgj7-g3m4-5g8c).
The same patches address the remaining reported lower-severity Undici alerts.
Remove the overrides when an intentionally reviewed Cloudflare tooling update
pins compatible fixed versions itself. The packages belong to development and
deployment tooling; they are not linked into the S3 firmware. Exact changed
platform-package licenses and integrity hashes were checked against the npm
registry before updating the existing tool-only exceptions.

| Source                                                                                                                                      | Finding used                                                  |
| ------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------- |
| [D1 limits](https://developers.cloudflare.com/d1/platform/limits/)                                                                          | Database/account storage and per-invocation/query bounds      |
| [D1 pricing](https://developers.cloudflare.com/d1/platform/pricing/)                                                                        | Daily rows, index write accounting, quota error behavior      |
| [D1 database API](https://developers.cloudflare.com/d1/worker-api/d1-database/)                                                             | Batch rollback contract                                       |
| [Workers limits](https://developers.cloudflare.com/workers/platform/limits/)                                                                | Request and CPU ceilings, I/O waiting distinction             |
| [Static Assets](https://developers.cloudflare.com/workers/static-assets/billing-and-limitations/)                                           | Authenticated Worker-first requests consume Worker usage      |
| [Workers Access](https://developers.cloudflare.com/workers/configuration/cloudflare-access/)                                                | Worker-wide or hostname Access protection                     |
| [Access JWT](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/validating-json/) | Verify trusted issuer/audience/signature, not an email header |
| [D1 import/export](https://developers.cloudflare.com/d1/best-practices/import-export-data/)                                                 | Owner backup and independent restore commands                 |
| [MIT standard text](https://opensource.org/license/mit)                                                                                     | Original-code license; copyright holder deliberately pending  |

CI action tags were resolved using the official GitHub repository API, then
committed as immutable references:

| Action                                                                                                                | Commit                                          |
| --------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------- |
| [actions/checkout](https://github.com/actions/checkout/commit/11d5960a326750d5838078e36cf38b85af677262)               | `11d5960a326750d5838078e36cf38b85af677262` (v4) |
| [actions/setup-node](https://github.com/actions/setup-node/commit/49933ea5288caeca8642d1e84afbd3f7d6820020)           | `49933ea5288caeca8642d1e84afbd3f7d6820020` (v4) |
| [actions/upload-artifact](https://github.com/actions/upload-artifact/commit/ea165f8d65b6e75b540449e92b4886f43607fa02) | `ea165f8d65b6e75b540449e92b4886f43607fa02` (v4) |

No CI run, cloud deployment, public release, notification provider, or physical
board test is implied by committing this workflow. See the validation matrix
for execution evidence.
