# Source and dependency review record

Source pins were reviewed on 2 October 2026. D1 pricing, Workers limits and
Access session duration were checked on 4 October. The latest npm security
review was on 19 December. Each date applies only to the items reviewed.
Exact versions and integrity hashes are in `package.json` and
`package-lock.json`. Run `npm run licenses` to check package license metadata.
Include the actual license files when redistributing dependencies. See
[hardware.md](hardware.md) for the hardware source commit and ESP-IDF version.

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

## npm security updates

On 19 December 2026, the shared schemas moved to
[Zod 4.6.7](https://github.com/advisories/GHSA-mrhx-c7xc-m3w5).
The gateway and dashboard Workers bundle Zod, as do the browser assets
shared by the dashboard and family views. Rebuild and deploy those outputs
to update a running installation. The family Worker script itself excludes Zod.

The dashboard build uses [Vite 8.3.8](https://github.com/advisories/GHSA-p4f5-76q4-ffq7).
The local development command runs the loopback proxy in `tools/dev.ts`.
Wrangler 4.116.0 and Miniflare 4.20260730.0 remain pinned. Under Miniflare,
npm overrides select [Undici 7.30.5](https://github.com/advisories/GHSA-2m5v-pch6-74hx),
[Sharp 0.35.6](https://github.com/advisories/GHSA-wq5f-xc86-pv6w) and
[ws 8.23.4](https://github.com/advisories/GHSA-37g9-w4hg-h9qr).
Sharp brings in [semver 7.8.6](https://github.com/advisories/GHSA-rfgr-cjwv-66j6).

When upgrading Miniflare, check the installed versions with
`npm ls undici sharp ws semver` and remove overrides as upstream versions
include the fixes. Run both `npm audit` and `npm audit --omit=dev` to cover
the toolchain and production dependencies. See the
[local validation record](evidence/dependencies-20261219.json).

### Earlier review

The 5 October security update kept Wrangler 4.116.0 and Miniflare
4.20260730.0 pinned. Scoped npm overrides selected Miniflare's **Undici 7.29.1**
and **Sharp 0.35.4**, including Sharp's patched native image libraries. These
versions addressed the October advisories for
[Undici TLS options](https://github.com/nodejs/undici/security/advisories/GHSA-w293-vg96-wgc3),
[Undici private-cache parsing](https://github.com/nodejs/undici/security/advisories/GHSA-4cwx-7wf7-3272)
and [Sharp/libheif](https://github.com/lovell/sharp/security/advisories/GHSA-rgj7-g3m4-5g8c).
Those patches also addressed the lower-severity Undici alerts from that review.
The [October results](evidence/family-ui-security-20261005.json) document
the earlier patches.

## Reference sources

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
