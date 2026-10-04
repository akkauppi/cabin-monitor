# Security

This project is supplementary monitoring. It does not control heating and is
not a certified frost-protection or safety system. The current release scope
and untested deployment and hardware gates are recorded in [STATUS.md](STATUS.md).

Report a suspected vulnerability through the repository's
[private vulnerability reporting form](https://github.com/akkauppi/cabin-monitor/security/advisories/new).
Include the affected version, reproduction steps and impact, using synthetic or
redacted examples. Do not post gateway tokens, Access JWTs,
Wi-Fi credentials, site plans, email addresses, or production databases in issues.

The gateway receives only its own bearer token. Its site is resolved by the
server from registration. Authenticated dashboard routes validate Cloudflare Access signatures
and registered roles. These are separate origins and separate authentication
boundaries. Configure Access and test every deployed hostname as described in
[deployment.md](docs/deployment.md). Review code changes that affect database
transactions, authentication, input bounds, dependencies, and HTML rendering.

If a gateway token leaks, revoke its registration immediately and provision a
fresh token. A physically accessible development board may expose stored
credentials. OTA images are authenticated, hashed and RSA-3072 signed, with
validated startup and rollback; the on-device results are in
[unattended operation](docs/unattended-test.md). Hardware Secure Boot and
flash/NVS encryption remain disabled and need a separate deliberate design. This implementation does not
burn eFuses or expose an unauthenticated firmware update endpoint.

Local synthetic fixtures and tests are safe to publish. Files under `.local/`,
`.dev.vars`, build outputs containing private configuration, and real backups
are private. `.gitignore` also excludes key/credential stores, database files and logs.
Inspect staged paths and run a redacted content scan before each commit; filename
exclusions alone cannot identify credentials pasted into source or documentation.
Review release artifacts and the complete history before publishing.

Security fixes target the current `main` branch and the firmware releases
identified in [STATUS.md](STATUS.md). This is a volunteer project; no response
time or support period is guaranteed. Older firmware may require an upgrade
rather than a backport. Publishing the source does not publish deployment
credentials or production firmware signing keys.

The optional family Worker is deliberately public and read-only when the owner
enables its site switch. It defaults disabled, checks the switch and exact host
before every response (including assets), and exposes no mutation, configuration,
discovery or ingestion routes. The dashboard switch requires verified admin and
same-origin intent. Current family responses omit hardware identifiers and
collector diagnostics; retained history queries stay scoped to the configured
site. All responses are no-store/noindex. Disabling prevents subsequent requests
but cannot retract values already viewed or copied. This is an explicit owner
sharing choice, not an Access authentication bypass on the private Worker.
