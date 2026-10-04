# Local development and owner deployment

The current installation runs three Workers and signed firmware 0.4.3, with
migrations 0001–0007. Its unattended test is in progress after recovery and cold-start
checks. Read [STATUS.md](../STATUS.md) before changing an existing deployment.
This guide separates loopback development from explicit owner deployment; a
clone intentionally lacks credentials, private configuration and OTA binaries.

## Local demonstration without cloud credentials

Install Node as required by `package.json`, Python 3, CMake and a C compiler. Use
the committed dependency lockfile. From the repository root:

```sh
npm ci
npm run build
npm run dev
```

Keep the dev command running. It generates an individual random local gateway
token under ignored `.local/`, registers five synthetic sensors, starts three
Workers sharing an ephemeral local D1 database, and serves the browser at
`http://127.0.0.1:8787`. The owner editor is at `http://127.0.0.1:8789`;
the machine API listens at port 8788 and the optional family view at port 8790. Both human proxies verify real signed
test JWTs and differ only in their fixed local database role. In a second terminal:

```sh
npm run simulate
npm run simulate -- --scenario duplicate
npm run simulate -- --scenario backfill --windows 15
npm run simulate -- --interval 60
```

The default online observation interval is five minutes, explicitly chosen by
the owner; `--interval 60` selects the supported one-minute simulator profile.
Five-minute storage reduces online resolution and delays new cloud evidence by
up to five minutes. Refresh the browser after the first upload or wait for its
next one-minute visible poll.
Local D1 data is reset when the harness restarts. Tokens remain in `.local/` and
are reused. The loopback-only proxy supplies a locally signed test JWT; the
Worker still verifies its signature and database role through the actual auth
code. This signer is absent from deployed Worker entry points. Do not expose the
local harness through a reverse proxy or tunnel.

For repeatable fixtures, fix both seed and start:

```sh
npm run simulate -- --print-only --seed 42 --start 2026-10-02T12:00:00Z --windows 3 --scenario backfill
npm run simulate -- --scenario malformed
npm run simulate -- --scenario conflict
npm run simulate -- --scenario unknown
```

`--print-only` emits JSON lines without credentials. Sending old fixed fixtures
after the 90-day replay horizon is correctly rejected. `outage` generates queued
windows and sends the current window first, then history; it models reconnection
ordering, not a physical network fault or a durable firmware queue. Counter-wrap
and restart scenarios exercise cloud metadata; raw BLE parser tests are in the
firmware suite.

Run checks independently to distinguish their results:

```sh
npm run typecheck
npm test
npm run test:firmware
python3 tools/test_tools.py
python3 tools/test_s3_bench.py
npm run licenses
npm exec playwright install chromium
npm run test:browser
npm run format:check
python3 tools/capacity.py --days 7 --output .local/capacity.json
```

## Owner-operated Cloudflare pilot

For account creation and a guided first deployment, start with the
[Cloudflare setup walkthrough](cloudflare-setup.md). It uses one dashboard
Worker-level Access application so the configured audience is unambiguous.

No repository publication, cloud deployment or account enrollment is performed
by these instructions automatically. Commands below are explicit owner actions
which create or modify account resources. Review account quotas and the measured
five-sensor capacity and diagnostics budget first. The owner needs a Cloudflare account with Workers,
D1 and Access available. Signed-in viewers need an allowed email and browser; the optional family link can permit read-only viewing without sign-in.

1. Authenticate Wrangler and create a database. Keep the returned database UUID.

   ```sh
   npx wrangler login
   npx wrangler d1 create cabin-monitor
   ```

2. Choose two names, such as `cabin-dashboard` and `cabin-gateway-api`. Their basic
   addresses are `<name>.<account-subdomain>.workers.dev`. Configure a self-hosted
   Access application by first creating a generic Hello World dashboard Worker,
   then enabling its **Access → All traffic** protection with an explicit email
   allowlist and one-time PIN or your existing identity provider. The starter
   contains no private data. Record that application's team issuer
   (`https://TEAM.cloudflareaccess.com`) and audience tag. Do not add a second,
   overlapping hostname application or protect the gateway origin with a human
   login policy. See [Workers Access setup](https://developers.cloudflare.com/workers/configuration/cloudflare-access/)
   and [one-time PIN](https://developers.cloudflare.com/cloudflare-one/integrations/identity-providers/one-time-pin/).

3. Generate private deploy configurations without editing application code. Replace
   these obvious placeholders with the values from your account:

   ```sh
   node tools/configure-cloud.mjs \
     --database-id YOUR_DATABASE_UUID \
     --hostname cabin-dashboard.YOUR_SUBDOMAIN.workers.dev \
     --issuer https://YOUR_TEAM.cloudflareaccess.com \
     --audience YOUR_64_HEX_ACCESS_AUDIENCE \
     --site-id cabin \
     --family-hostname cabin-family.YOUR_SUBDOMAIN.workers.dev
   ```

   This writes `.local/cloud/dashboard.wrangler.json` and
   `.local/cloud/gateway-api.wrangler.json` and `.local/cloud/family.wrangler.json`, with absolute local build paths.
   It deploys nothing and contains no Cloudflare account credentials. The checked-in
   configuration intentionally fails closed until its placeholders are supplied.

4. Create the site and human roles without registering synthetic sensors or issuing
   a device token. Both the Access allowlist and the D1 role are required.

   ```sh
   node tools/seed.mjs --site-only --output .local/production \
     --site-id cabin --site-name 'My cabin' \
     --owner OWNER_EMAIL --viewer INVITED_EMAIL
   npx wrangler d1 migrations apply cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json
   npx wrangler d1 execute cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json --file .local/production/site.sql
   ```

   Review the private SQL before applying it. Existing sites and roles are not
   overwritten. Other ESP32 bridges get independent credentials and an explicit
   sensor assignment in the same site. The tested site limit remains five tags;
   the owner's initial installation has four. Headless board support and showing
   remote bridge readings on the RLCD remain separate work.

5. Prepare the matching signed assets/catalog as described below before deploying
   the gateway. Within the authorized deployment task, deploy the prepared build/configuration:

   ```sh
   npm run build
   npx wrangler deploy --config .local/cloud/gateway-api.wrangler.json
   npx wrangler deploy --config .local/cloud/dashboard.wrangler.json
   npx wrangler deploy --config .local/cloud/family.wrangler.json
   ```

   In Workers & Pages, confirm the **dashboard Worker's** existing All traffic
   Access protection and intended allowlist remain active. Deploying replaces
   the starter code. Worker-level Access protects its associated hostnames and
   previews; the application also enforces one exact configured hostname.
   Preview URLs are disabled in the supplied configs. If using a custom domain,
   configure that exact hostname and regenerate the deployment config. The old
   workers.dev URL then fails the application's hostname check; disabling it in
   the private config is also supported. For any route, choose fail-closed behavior.

6. Verify direct, untrusted access to `/`, `/api/current`, `/api/me` and a built
   asset URL on every hostname. It must receive an Access challenge or rejection,
   never data. Check an invited viewer, an uninvited email, expired JWT, wrong
   audience, alternate hostname and direct asset requests. The gateway must
   return 401 without its device token, never an HTML login challenge. Preserve
   results privately in the deployment validation record. Local tests do not
   replace this account-specific check.

7. Prepare a fresh enrollment credential shortly before physical setup. The site
   must exist; this command intentionally refuses to replace an existing gateway.

   ```sh
   node tools/enrollment.mjs --site-id cabin --gateway-id cabin-gateway \
     --expires-minutes 30 --output .local/enroll-cabin-gateway
   npx wrangler d1 execute cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json --file .local/enroll-cabin-gateway/enrollment.sql
   ```

   For a new board, flash a signed generic image following [firmware instructions](../firmware/README.md).
   USB setup is physically verified; use [provisioning](provisioning.md#setup-over-usb)
   with a private JSON file. The alternative browser portal still needs its final
   physical retest. To try it, join the unique setup network and open
   `http://192.168.4.1`, and enter cabin Wi-Fi, the HTTPS machine Worker origin and
   the credential from the private `enrollment-token` file. Never copy it into a
   URL or screenshot. Saving persists an independently generated device token and
   redemption ID before restart; a lost cloud response can safely retry.

   In the private dashboard, the administrator opens the new bridge's
   **Asetukset** panel, selects **Etsi lähellä olevat anturit**, and adds and names the
   intended tags before saving. Discovery works from a phone or computer without
   USB. Four sensors are expected initially; zero through five assignments are
   supported. Ordering, local warnings and update interval remain optional.
   The gateway checks for discovery/configuration changes every 30 seconds,
   validates newer settings and saves them locally. Discovery uses migration
   `0003_discovery.sql` and the gateway Worker's five-minute cleanup schedule;
   keep that `triggers.crons` setting in the generated deployment configuration.
   No Cloudflare account credentials belong on the ESP32. Apply the acceptance
   checks to each new installation; the existing device’s results do not prove a new board or network.

Apply migration 0006 after the 0005 backfill/audit and a private backup rehearsal.
Apply additive migration 0007 for health/alerts/OTA before deploying current
Workers. For a new empty database, apply all seven migrations in order; no
historical backfill is needed. Deploy all three Workers, preserving the gateway cron. Retention is 30 days
of five-minute detail (7 days at one minute), at least five years of hourly and
ten years of daily summaries. Owner cleanup can shorten detail once, with
preview/confirmation, without shortening those aggregate horizons. A job removes
at most 400 rows of each class per transaction and resumes on schedule.

Including one bridge’s 30-day health data, the complete five-sensor model measures
about 139.2 MB at five-minute intervals or 319.0 MB with one-minute uploads/seven-day detail. This includes long-term
summaries, indexes and retry receipts; both leave over 30% of 500 MB free in the
local model. See [policy, deployment steps and evidence](history-storage.md).
Inspect D1 Metrics for reads/writes, storage and query errors, plus Worker CPU.
Local SQLite sizing is not remote billing or performance validation. Maintain
independent backups and verify backlog recovery.

## Firmware assets and existing installations

The gateway's Worker-first static asset binding points to `.local/ota-assets`.
That directory is deliberately absent from Git. The checked-in catalog contains
release hashes and metadata, not the binaries or signing key. Before redeploying
an existing gateway from a new checkout, securely restore the exact catalog
binaries to `.local/ota-assets/firmware/<sha256>.bin` and verify their size/hash.
Never replace them with a rebuild bearing the same version.

For a new signed release, follow [firmware staging](../firmware/README.md#stage-an-ota-release).
The staging helper verifies the new image and every retained catalog asset.
For a new independent installation, establish its own catalog and signing key;
the current catalog is not a universal set of redistributable build outputs.
A clone is sufficient for local web development, not a production OTA deployment.

Deploy gateway assets/catalog first, then the owner Worker catalog. Both
represent the same available releases. Request an update only after the binary
is available and the bridge is healthy, through **Laitteen tila ja ilmoitukset**.
The device's signature/startup/rollback checks remain mandatory. A schema or
journal change must be compatible with the fallback firmware.

The existing field unit is unattended. Preserve its database, identity, sensor
assignments, signing key and cron when performing an authorized maintenance task.
Do not replay new-account setup, enrollment or full-flash commands against it.

## Optional manually dispatched deployment workflow

`.github/workflows/deploy.yml` is a **disabled deployment scaffold**, not the
current verified release path. It requires `DEPLOYMENTS_ENABLED=true` and manual
`DEPLOY PILOT` input, but presently does not restore/stage private OTA assets or
deploy the optional family Worker. Keep it disabled until those steps, migration
backup handling and release validation are implemented for the intended installation.
The manual deployment procedure above is the current path.

If completing the workflow later, use a `production` environment with the intended
reviewer/branch settings. Supply scoped `CLOUDFLARE_API_TOKEN` and
`CLOUDFLARE_ACCOUNT_ID` secrets plus its declared `CABIN_*` variables. Store secrets
in the environment, never YAML. Its existing commands assume an already-created
D1 database and Access application; they do not create accounts or register devices.
No GitHub workflow has been executed remotely as part of the recorded validation.

CI produces generic compile candidates with a disposable signing key, checksums
and retained notices. They cannot update this production bridge. CI does not
publish a GitHub Release. Resolve the copyright-holder placeholder and SDK
redistribution checklist before publishing release artifacts.

## Revocation and recovery

To revoke a compromised gateway, prepare and review a small private SQL file:

```sql
UPDATE gateways SET revoked_at=unixepoch() WHERE id='cabin-gateway';
```

Execute it with the same owner-controlled `wrangler d1 execute ... --remote
--file` command. The next upload must fail authentication. Generate a new token
in a separate private output directory and rotate the token hash only after
reviewing the intended gateway row. The firmware must receive the replacement
through the applicable physical provisioning process. Automated token rotation is not implemented. The physical portal repairs Wi-Fi
while preserving credentials; replacing a revoked device token currently requires
an explicit owner USB maintenance procedure. It never silently re-enrolls an
existing gateway or changes its endpoint while history is queued. Never publish the token in a URL,
issue, shell history, release binary or screenshot.

## Backup and separate restore

A private complete SQL export includes sensor inventory, user emails, token
hashes, readings and durable evaluation work. Store it encrypted outside this
Cloudflare account; R2 in the same account is not an independent backup. Export
can temporarily block database requests, so perform it during an operator-selected
window. Current [D1 import/export commands](https://developers.cloudflare.com/d1/best-practices/import-export-data/):

```sh
mkdir -p .local/backups
npx wrangler d1 export cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json --output .local/backups/cabin.sql
sha256sum .local/backups/cabin.sql > .local/backups/cabin.sql.sha256
npx wrangler d1 create cabin-monitor-restore-check
npx wrangler d1 execute cabin-monitor-restore-check --remote --file .local/backups/cabin.sql
npx wrangler d1 execute cabin-monitor-restore-check --remote --command 'PRAGMA foreign_key_check;'
npx wrangler d1 execute cabin-monitor-restore-check --remote --command 'SELECT count(*) FROM observations; SELECT count(*) FROM latest_readings; SELECT count(*) FROM user_roles; SELECT count(*) FROM evaluation_work;'
```

Never restore over the production database for a test. Compare full exported
contents and representative latest/history queries, not only row counts. A separate cloud
restore rehearsal remains unperformed; run it as an explicit maintenance task. `python3 tools/verify-backup.py PATH_TO_OFFLINE_SQLITE_SNAPSHOT` exports
and restores into a separate temporary SQLite database, checking every table's
row digest, foreign keys and database integrity. `tools/test_tools.py` exercises
that process on synthetic readings/configuration/work. That local result does
not establish remote D1 recovery. Include health, alerts and update-job tables
in any new all-table restore audit.

Time Travel is an additional account recovery tool with plan-dependent limits;
it does not replace independent exports. Bounded raw-detail retention is active. Scheduled independent backups, R2 uploads
and external notifications are not enabled; health alerts are dashboard-only.

Optional family viewing and the history UI are documented in [family-test.md](family-test.md). Apply all seven migrations and include `--family-hostname` when generating the third Worker configuration. The owner dashboard remains protected by Access; the family Worker is controlled by the owner switch.

For migration 0005, deploy the updated gateway and backfill pre-existing records
before deploying history readers. Follow [summary storage](history-storage.md).
