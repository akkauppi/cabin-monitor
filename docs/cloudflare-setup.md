# Cloudflare setup for the cabin owner

This guide starts with no Cloudflare account and ends with a private Cabin Monitor
pilot. **You can complete steps 1–3 now and stop there.** They prepare the account;
the later steps create cloud resources and deploy the application. For the existing installation, consult [current status](../STATUS.md) before
repeating resource creation.

Checked against official documentation on **3 October 2026**. Dashboard wording
can change; the linked Cloudflare pages are the reference. The project's remote
deployment and account-specific access checks are recorded in [current status](../STATUS.md).

The current software can receive gateway uploads, store observations, show current
readings, let an owner configure sensors, and compare Finnish history charts.
Hourly/daily extrema and bounded retention are active. Migration 0007 adds
dashboard health/outage history and signed OTA; external notifications and floor
plans remain unimplemented. The existing installation is now in its unattended
test. Use [current status](../STATUS.md) for the latest evidence.

## What you need

| Item                                      | Purpose                                                                                                  |
| ----------------------------------------- | -------------------------------------------------------------------------------------------------------- |
| Your own email account                    | Cloudflare ownership, account recovery, and your dashboard login                                         |
| An authenticator or security key          | Protect the Cloudflare owner account                                                                     |
| Payment details for Zero Trust onboarding | Cloudflare currently requests these even when selecting its Free plan; review the plan before confirming |
| Invited viewers' email addresses          | Needed for signed-in viewing; optional public family link uses no login                                  |
| This repository and Node.js 22.12+        | Build and deploy from your computer; Node 24 is the tested version                                       |
| Cabin Wi-Fi details, later                | Enter directly in the ESP32 setup portal                                                                 |

The initial deployment uses Cloudflare-provided `workers.dev` addresses, so you
do not need to buy a domain or move an existing website. Cloudflare describes
these addresses as suitable for personal/hobby projects; custom domains remain
an optional later step. [About workers.dev](https://developers.cloudflare.com/workers/configuration/routing/workers-dev/)

Only the owner needs a Cloudflare account. Family members can use the optional
owner-enabled read-only link without signing in, or a browser and a code sent
to their permitted email address. They do not need Wrangler, a
Cloudflare account, a VPN, or software installed on their phone.

## 1. Create and secure your account

1. Open [Cloudflare sign-up](https://dash.cloudflare.com/sign-up).
2. Create your account using an email address you control and a unique password.
3. Follow the verification link Cloudflare sends to that email address.
4. After verification, open **My Profile → Authentication** and enable two-factor
   authentication using an authenticator or security key. Save recovery codes in
   your password manager or another safe place.

Keep the account password and recovery codes private; neither belongs in Cabin
Monitor configuration. [Account creation](https://developers.cloudflare.com/fundamentals/account/create-account/),
[email verification](https://developers.cloudflare.com/fundamentals/user-profiles/verify-email-address/),
[two-factor authentication](https://developers.cloudflare.com/fundamentals/user-profiles/2fa/)

You can skip domain registration and website onboarding for this project. Open
**Workers & Pages** in your account and check its **Your subdomain** setting.
Choose an available name such as `my-cabin-account` and record it. This creates
the naming base `my-cabin-account.workers.dev`; it is separate from the Zero
Trust team name in the next step. Keep the **Workers Free** plan for the initial
pilot unless you deliberately choose an upgrade after measuring usage.

## 2. Enable Zero Trust and email-code login

Open **Zero Trust** in the Cloudflare dashboard and complete its organization
setup. Choose a unique team name, for example `my-cabin-team`. Record the resulting
team domain:

```text
https://my-cabin-team.cloudflareaccess.com
```

This is the application's `ACCESS_ISSUER`. Select the **Zero Trust Free** plan
if it is suitable for the users shown in your account. Current onboarding
documentation requires payment details even for that plan and says the Free
selection is not charged. Read the actual confirmation screen before accepting;
do not select a paid trial or upgrade just to continue.
[Zero Trust onboarding](https://developers.cloudflare.com/cloudflare-one/setup/)

New organizations currently default to Cloudflare-account login. To let family
members sign in by email code, go to **Zero Trust → Integrations → Identity
providers → Add new identity provider** and add **One-time PIN**. It must also be
enabled for the dashboard application created below.
[One-time PIN setup](https://developers.cloudflare.com/cloudflare-one/integrations/identity-providers/one-time-pin/)

These login emails are provided by Access. They do **not** enable cabin
temperature-warning emails; those are a separate, future notification feature.

## 3. Record the choices and stop here if desired

Choose these names now. The commands below use them consistently:

| Setting              | Value used in this guide                               |
| -------------------- | ------------------------------------------------------ |
| Site ID              | `cabin`                                                |
| Database name        | `cabin-monitor`                                        |
| Dashboard Worker     | `cabin-dashboard`                                      |
| Gateway Worker       | `cabin-gateway-api`                                    |
| First gateway ID     | `cabin-gateway`                                        |
| Dashboard hostname   | `cabin-dashboard.YOUR_SUBDOMAIN.workers.dev`           |
| Gateway HTTPS origin | `https://cabin-gateway-api.YOUR_SUBDOMAIN.workers.dev` |

Keep private notes under the repository's ignored `.local/` directory or in your
password manager:

```text
Cloudflare account selected:
Workers subdomain:
Zero Trust team issuer:
Owner email:
Invited viewer emails:
Dashboard hostname:
D1 database UUID:                     (filled in at step 4)
Dashboard Access application AUD:     (filled in at step 5)
```

The database UUID, issuer, audience and hostnames are configuration identifiers,
not login secrets. Keep the account password, recovery codes, Wrangler login,
Wi-Fi password and gateway enrollment/device tokens out of chat, Git, screenshots
and issue reports. There is no need to provide a Cloudflare account password or
API key to the ESP32.

**Account preparation is complete here.** Steps 4 onward are the owner's explicit
cloud-creation/deployment actions. The ESP32 can be tested locally before them.

## 4. Log in from this computer and create D1

Open a terminal in the repository root. On this computer that is
`/home/antti/mokki`; other users should use their own checkout directory.

```sh
npm ci
npx wrangler login
npx wrangler whoami
```

Wrangler opens a browser for you to approve its login. Check that `whoami` shows
the intended account. If you have multiple accounts, select the intended one
when prompted; do not create a database until the choice is clear.

Create the one database shared by the gateway, private dashboard and optional family Worker:

```sh
npx wrangler d1 create cabin-monitor
```

Copy the returned `database_id` UUID into your notes. If Wrangler offers to add
it to a configuration file automatically, decline: the project generates two
private configurations in step 6. If the database already exists, use its UUID
from the D1 dashboard instead of creating a second database.
[D1 creation and bindings](https://developers.cloudflare.com/d1/get-started/)

## 5. Create the dashboard shell and its Access protection

First create a simple **Hello World** Worker through **Workers & Pages → Create
application**, naming it exactly **`cabin-dashboard`**, and deploy that starter.
It contains no Cabin Monitor code, credentials or readings. This creates the
Worker so its Access application can be configured before private data is added.
Do not connect a GitHub repository or upload project files here.
[Create a Worker in the dashboard](https://developers.cloudflare.com/workers/get-started/dashboard/)

Open that Worker's **Access** tab:

1. Choose **Protect this Worker behind Access** and **All traffic**.
2. Set an **Allow** policy containing your individual owner and viewer email
   addresses. Use exact emails; avoid `Everyone` or a whole email-provider domain.
3. Apply the policy. In its Access application, enable **One-time PIN** login.
4. Open the dashboard hostname in a private browser window and check that you
   must sign in before seeing the starter response.

Use protection for this single Worker. Do not enable **Protect all Workers → All
traffic**: a human login challenge on the gateway Worker would prevent ESP32
uploads. Worker-level protection covers the dashboard's associated domains and
previews. Keep one dashboard Access application; overlapping hostname applications
can select a different audience.
[Access for Workers and policy precedence](https://developers.cloudflare.com/workers/configuration/cloudflare-access/)

In **Zero Trust → Access controls → Applications**, configure this dashboard
application, then copy **Additional settings → Application Audience (AUD) Tag**.
It is a 64-character hexadecimal value. This goes into `ACCESS_AUD`, together
with the team issuer recorded earlier. If you delete and recreate this Access
application, update the audience in the deployed configuration.
[Find the audience tag](https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/validating-json/)

## 6. Generate private configuration and register people

Replace all uppercase placeholders before running these commands. Keep the
dashboard name identical to the starter Worker created in step 5.

```sh
node tools/configure-cloud.mjs \
  --database-id YOUR_DATABASE_UUID \
  --hostname cabin-dashboard.YOUR_SUBDOMAIN.workers.dev \
  --issuer https://YOUR_TEAM.cloudflareaccess.com \
  --audience YOUR_64_HEX_ACCESS_AUDIENCE \
  --site-id cabin
```

This prepares `.local/cloud/dashboard.wrangler.json` and
`.local/cloud/gateway-api.wrangler.json`. It does not deploy. Both point to the
same database; the dashboard has the trusted Access settings. Preview URLs are
disabled, every dashboard request goes through authentication, and the application
rejects hostnames other than the one configured above.

Register your owner role and one viewer, using the same emails as the Access
allowlist:

```sh
node tools/seed.mjs --site-only --output .local/production \
  --site-id cabin --site-name 'My cabin' \
  --owner 'YOUR_OWNER_EMAIL' --viewer 'YOUR_VIEWER_EMAIL'
```

Review `.local/production/site.sql` in your editor. It should contain your site
and the intended people only. If setting up just yourself, the helper currently
still takes a distinct viewer address: use `unused@example.invalid` and remove
that viewer's `INSERT INTO user_roles` line from the private SQL before applying
it. To add more viewers, add corresponding rows, for example:

```sql
INSERT INTO user_roles(site_id,email,role)
VALUES('cabin','another-invited-person@example.invalid','viewer')
ON CONFLICT DO NOTHING;
```

Replace that example email with the intended lowercase address. Access determines
who can sign in; the project's D1 `user_roles` table determines who can view or
administer the site. **A person needs both.** Do not invite family members as
Cloudflare account administrators merely so they can view the cabin dashboard.

Apply the schema and the reviewed site data:

```sh
npx wrangler d1 migrations apply cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json
npx wrangler d1 execute cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json --file .local/production/site.sql
```

These commands change the remote database. `--site-only` does not register sample
sensors or issue a device credential. Rerunning the generated inserts preserves
existing roles; editing this file later will not silently change an existing
viewer's role.

## 7. Deploy and check privacy before enrollment

Prepare signed gateway assets/catalog first, including the originals needed when
redeploying an existing installation. See [firmware assets](deployment.md#firmware-assets-and-existing-installations).
Build and deploy the gateway and owner applications explicitly:

```sh
npm run build
npx wrangler deploy --config .local/cloud/gateway-api.wrangler.json
npx wrangler deploy --config .local/cloud/dashboard.wrangler.json
```

The dashboard command replaces the starter code in the existing Worker. Confirm
that its Access protection is still enabled for **All traffic**. The gateway
Worker serves a machine API: leave human Access off that Worker. It requires its
own device or enrollment credential on the relevant endpoints.

Perform these checks before entering device credentials:

| Check                                                       | Expected result                                                   |
| ----------------------------------------------------------- | ----------------------------------------------------------------- |
| Private browser, dashboard `/`                              | Access sign-in required                                           |
| Same browser, direct dashboard `/api/current` and `/api/me` | Sign-in challenge or rejection; no readings                       |
| Direct dashboard JavaScript/CSS asset URL without a session | Sign-in challenge or rejection                                    |
| Owner email signs in                                        | Empty site and owner controls, until a gateway is enrolled        |
| Invited viewer signs in                                     | Read-only dashboard                                               |
| Uninvited email                                             | No access                                                         |
| Alternate hostname or preview URL                           | Disabled, protected, or application rejection; never private data |

Check machine authentication without providing a token:

```sh
curl --include https://cabin-gateway-api.YOUR_SUBDOMAIN.workers.dev/v1/config
```

Expect an HTTP **401** JSON response. An HTML login page or Access redirect means
human Access is incorrectly intercepting the machine API. A successful unauthenticated
response is also a failed check. Do not work around either problem by putting
Cloudflare account credentials on the device.

Record the date and results privately. The automated local tests cannot establish
that your actual Cloudflare hostname, Access policy and account settings are
correct. See [deployment validation and backups](deployment.md).

## 8. Enroll the ESP32 when ready

Create a short-lived enrollment credential immediately before setup:

```sh
node tools/enrollment.mjs --site-id cabin --gateway-id cabin-gateway \
  --expires-minutes 30 --output .local/enroll-cabin-gateway
npx wrangler d1 execute cabin-monitor --remote --config .local/cloud/gateway-api.wrangler.json --file .local/enroll-cabin-gateway/enrollment.sql
```

The helper creates private files and the SQL creates a new gateway registration.
Expiry starts when the helper runs. Do not rerun this against an existing gateway
ID to rotate a credential; it deliberately refuses to replace the registration.
Follow [provisioning and recovery](provisioning.md) for an existing device.

USB setup is physically verified and documented in [provisioning](provisioning.md#setup-over-usb).
The on-screen temporary Wi-Fi network is an alternative; its corrected HTTP portal
still needs a physical browser retest. In the portal at `http://192.168.4.1`, enter:

- Cabin Wi-Fi name and password.
- The machine origin `https://cabin-gateway-api.YOUR_SUBDOMAIN.workers.dev`.
- The contents of `.local/enroll-cabin-gateway/enrollment-token`.

Never enter the human dashboard address as the upload endpoint. The device saves
its own long-term credential before redeeming the one-use enrollment credential,
so losing the enrollment response does not require exposing an account key.

Open the private dashboard as owner on your phone or computer, open the gateway's
**Asetukset** panel, and select **Etsi lähellä olevat anturit**. Choose **Lisää tämä anturi**
on each tag you recognize, enter its room name, and **Tallenna asetukset**. The
online bridge performs the scan; no USB connection or tag ID typing is needed.
Warm one tag in your hand during the scan to distinguish similar readings.
Results expire after five minutes; repeat the scan when necessary. Four sensors
are planned; the tested site limit is five. Keep the default five-minute
storage/upload profile initially. Verify each assigned sensor's
freshness locally and online; an empty or stale reading is not a successful
sensor-range test.

Additional ESP32 bridges need their own gateway IDs and credentials. Keep one
authoritative bridge assignment per sensor. Board-specific support and hardware
acceptance remain separate from cloud account setup.

## Everyday viewing and ongoing costs

For the public read-only option, generate the third Worker with `--family-hostname`,
deploy it and enable the owner switch as described in the [family guide](family-test.md).
Owner settings and diagnostics remain protected by Access.

For signed-in viewing, give a family member the private dashboard bookmark. They enter their permitted
email, request a login code, and paste the code from their inbox. A missing code
can mean the address is not allowlisted; the Access page intentionally does not
reveal this. Check the allowlist and spam folder. They can read values and ages
without administering Cloudflare. To remove a person, remove both their Access
allowlist entry and their D1 role, and revoke any active Access sessions.

Recheck the live plan limits before deployment. D1 and Workers limits rechecked on 4 October 2026:

| Service on Free | Documented boundary                                                      |
| --------------- | ------------------------------------------------------------------------ |
| Workers         | 100,000 requests/day; 10 ms CPU per invocation                           |
| D1 database     | 500 MB per database                                                      |
| D1 account      | 5 GB combined storage; 5 million rows read/day; 100,000 rows written/day |

[Workers pricing](https://developers.cloudflare.com/workers/platform/pricing/),
[D1 limits](https://developers.cloudflare.com/d1/platform/limits/),
[D1 pricing and quota behavior](https://developers.cloudflare.com/d1/platform/pricing/)

Four sensors at five-minute resolution create 1,152 base observation rows/day and
288 regular combined uploads/day per gateway. These are arithmetic estimates,
not total usage: indexes, authentication, configuration, current-state updates,
one-minute health heartbeats, 30-second discovery/control polls, retries and browser requests add work. Review D1 row/storage metrics and Workers
CPU/errors after deployment and after backlog recovery. Free quotas are shared
with other applications in the account. Exhausted D1 quotas cause failures;
they do not guarantee continuous service or silently increase capacity.

Migration 0006 and the gateway cron keep 30 days of five-minute detail (7 days
for one-minute uploads), five years of hourly summaries and ten years of daily
summaries. The owner can preview and confirm shorter detail cleanup. The full
five-sensor model including one bridge’s 30-day diagnostics measures about 139.2 MB
at the normal interval, including retained years, indexes and replay receipts. See [retention policy](history-storage.md).
Keep independent backups using the
[export/restore instructions](deployment.md#backup-and-separate-restore).

Apply all seven migrations for the current software. Health and outage/recovery
alerts appear only in the owner dashboard; the owner selected no external delivery.
Email, Telegram or push would require a separately authorized implementation.
Access login codes already work independently of any sensor-alert sending service.

## Troubleshooting the first deployment

| Symptom                                                        | Check                                                                                                |
| -------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| Browser asks for a Cloudflare account instead of an email code | Add One-time PIN as an identity provider and enable it for this Access application                   |
| Login succeeds, then `not_invited`                             | The signed-in email needs a matching lowercase D1 role for site `cabin`                              |
| `access_token_invalid` after login                             | Team issuer and audience must match the Access application actually protecting this request          |
| `hostname_not_allowed`                                         | Open the exact configured hostname; regenerate the private configuration if deliberately changing it |
| `access_not_configured`                                        | Required deployment variables are missing; do not remove authentication to fix this                  |
| Gateway receives HTML instead of JSON                          | An account-wide or Worker Access rule is intercepting the machine endpoint                           |
| Gateway cannot redeem enrollment                               | Check expiry, applied SQL, endpoint and Wi-Fi; a used credential cannot enroll another device        |
| Gateway is online but no sensor values appear                  | Assign the intended IDs and check actual BLE reception and freshness                                 |
| D1/Worker quota or CPU errors                                  | Inspect account usage and catch-up load before changing profiles or plans                            |

For later deployments, keep using the private Wrangler files and preserve the
database and Access application. A custom domain requires a deliberate hostname
and configuration change; it is not necessary to get started.
