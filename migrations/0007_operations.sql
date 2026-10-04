PRAGMA foreign_keys = ON;

ALTER TABLE gateways ADD COLUMN health_at INTEGER;
ALTER TABLE gateways ADD COLUMN operations_checked_at INTEGER;
ALTER TABLE gateways ADD COLUMN health_json TEXT CHECK(health_json IS NULL OR json_valid(health_json));

-- Five-minute diagnostic samples, separate from permanent temperature history.
CREATE TABLE gateway_health (
  gateway_id TEXT NOT NULL REFERENCES gateways(id) ON DELETE CASCADE,
  bucket_at INTEGER NOT NULL,
  received_at INTEGER NOT NULL,
  boot_id TEXT NOT NULL,
  uptime_ms INTEGER NOT NULL,
  queue_depth INTEGER NOT NULL,
  minimum_heap INTEGER NOT NULL,
  payload TEXT NOT NULL CHECK(json_valid(payload)),
  PRIMARY KEY(gateway_id,bucket_at)
) WITHOUT ROWID;
CREATE INDEX gateway_health_expiry ON gateway_health(bucket_at);

CREATE TABLE alert_settings (
  site_id TEXT PRIMARY KEY REFERENCES sites(id) ON DELETE CASCADE,
  bridge_minutes INTEGER NOT NULL DEFAULT 15 CHECK(bridge_minutes BETWEEN 10 AND 120),
  sensor_minutes INTEGER NOT NULL DEFAULT 20 CHECK(sensor_minutes BETWEEN 15 AND 240)
);
CREATE TABLE alert_state (
  site_id TEXT NOT NULL REFERENCES sites(id) ON DELETE CASCADE,
  subject TEXT NOT NULL,
  active INTEGER NOT NULL CHECK(active IN (0,1)),
  changed_at INTEGER NOT NULL,
  message TEXT NOT NULL,
  PRIMARY KEY(site_id,subject)
) WITHOUT ROWID;
CREATE TABLE alert_events (
  id INTEGER PRIMARY KEY,
  site_id TEXT NOT NULL REFERENCES sites(id) ON DELETE CASCADE,
  subject TEXT NOT NULL,
  active INTEGER NOT NULL CHECK(active IN (0,1)),
  created_at INTEGER NOT NULL,
  message TEXT NOT NULL
);
CREATE INDEX alert_events_site ON alert_events(site_id,id);
CREATE TRIGGER alert_open AFTER INSERT ON alert_state WHEN NEW.active=1 BEGIN
  INSERT INTO alert_events(site_id,subject,active,created_at,message)
    VALUES(NEW.site_id,NEW.subject,NEW.active,NEW.changed_at,NEW.message);
END;
CREATE TRIGGER alert_change AFTER UPDATE ON alert_state WHEN NEW.active<>OLD.active BEGIN
  INSERT INTO alert_events(site_id,subject,active,created_at,message)
    VALUES(NEW.site_id,NEW.subject,NEW.active,NEW.changed_at,NEW.message);
END;

-- One explicit owner-authorized update per bridge; never an automatic rollout.
CREATE TABLE gateway_updates (
  gateway_id TEXT PRIMARY KEY REFERENCES gateways(id) ON DELETE CASCADE,
  request_id TEXT NOT NULL CHECK(length(request_id)=32),
  sha256 TEXT NOT NULL CHECK(length(sha256)=64),
  version TEXT NOT NULL,
  elf_sha256 TEXT NOT NULL CHECK(length(elf_sha256)=64),
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL,
  status TEXT NOT NULL CHECK(status IN ('queued','downloading','booting','confirmed','failed','cancelled','expired')),
  detail TEXT NOT NULL DEFAULT ''
);
