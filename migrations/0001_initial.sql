PRAGMA foreign_keys = ON;

CREATE TABLE sites (
  id TEXT PRIMARY KEY,
  name TEXT NOT NULL,
  timezone TEXT NOT NULL DEFAULT 'Europe/Helsinki',
  sensor_limit INTEGER NOT NULL DEFAULT 5 CHECK(sensor_limit BETWEEN 1 AND 5)
);
CREATE TABLE user_roles (
  site_id TEXT NOT NULL REFERENCES sites(id),
  email TEXT NOT NULL,
  role TEXT NOT NULL CHECK(role IN ('viewer','admin')),
  PRIMARY KEY(site_id,email)
);
CREATE TABLE gateways (
  id TEXT PRIMARY KEY,
  site_id TEXT NOT NULL REFERENCES sites(id),
  token_hash TEXT NOT NULL UNIQUE CHECK(length(token_hash)=64),
  revoked_at INTEGER,
  last_contact_at INTEGER,
  firmware_version TEXT,
  boot_id TEXT,
  uptime_ms INTEGER,
  queue_depth INTEGER,
  oldest_queued_at INTEGER,
  config_version INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX gateways_site ON gateways(site_id);
CREATE TABLE sensors (
  id INTEGER PRIMARY KEY,
  site_id TEXT NOT NULL REFERENCES sites(id),
  gateway_id TEXT NOT NULL REFERENCES gateways(id),
  external_id TEXT NOT NULL CHECK(length(external_id)=12),
  name TEXT NOT NULL,
  display_order INTEGER NOT NULL DEFAULT 0,
  enabled INTEGER NOT NULL DEFAULT 1 CHECK(enabled IN (0,1)),
  UNIQUE(gateway_id,external_id),
  UNIQUE(site_id,external_id)
);
CREATE INDEX sensors_site ON sensors(site_id,display_order);
CREATE TRIGGER sensor_registration_scope BEFORE INSERT ON sensors BEGIN
  SELECT CASE WHEN NOT EXISTS(SELECT 1 FROM gateways WHERE id=NEW.gateway_id AND site_id=NEW.site_id)
    THEN RAISE(ABORT,'sensor_site_mismatch') END;
  SELECT CASE WHEN EXISTS(SELECT 1 FROM sensors WHERE site_id=NEW.site_id AND external_id=NEW.external_id AND gateway_id<>NEW.gateway_id)
    THEN RAISE(ABORT,'sensor_already_assigned') END;
  -- BEFORE INSERT also runs for an idempotent ON CONFLICT DO NOTHING. An
  -- existing assignment does not consume another sensor slot.
  SELECT CASE WHEN NEW.enabled=1
    AND NOT EXISTS(SELECT 1 FROM sensors WHERE site_id=NEW.site_id AND external_id=NEW.external_id AND gateway_id=NEW.gateway_id)
    AND (SELECT count(*) FROM sensors WHERE site_id=NEW.site_id AND enabled=1) >=
    (SELECT sensor_limit FROM sites WHERE id=NEW.site_id)
    THEN RAISE(ABORT,'sensor_limit') END;
END;
CREATE TRIGGER sensor_assignment_update BEFORE UPDATE OF site_id,gateway_id,external_id,enabled ON sensors BEGIN
  -- History belongs to this stable site/sensor identity. Reassignment changes
  -- only its collector, never which sensor or site the history describes.
  SELECT CASE WHEN NEW.site_id<>OLD.site_id OR NEW.external_id<>OLD.external_id
    THEN RAISE(ABORT,'sensor_identity_immutable') END;
  SELECT CASE WHEN NOT EXISTS(SELECT 1 FROM gateways WHERE id=NEW.gateway_id AND site_id=NEW.site_id)
    THEN RAISE(ABORT,'sensor_site_mismatch') END;
  SELECT CASE WHEN NEW.enabled=1 AND OLD.enabled=0
    AND (SELECT count(*) FROM sensors WHERE site_id=NEW.site_id AND enabled=1) >=
    (SELECT sensor_limit FROM sites WHERE id=NEW.site_id)
    THEN RAISE(ABORT,'sensor_limit') END;
END;
CREATE TABLE observations (
  gateway_id TEXT NOT NULL REFERENCES gateways(id),
  record_id TEXT NOT NULL,
  sensor_id INTEGER NOT NULL REFERENCES sensors(id),
  content_hash TEXT NOT NULL,
  window_start INTEGER,
  window_end INTEGER,
  observed_at INTEGER,
  last_packet_at INTEGER,
  received_at INTEGER NOT NULL,
  clock_quality TEXT NOT NULL CHECK(clock_quality IN ('synchronized','rtc','reconstructed','unknown')),
  measurement_count INTEGER NOT NULL,
  payload TEXT NOT NULL CHECK(json_valid(payload)),
  PRIMARY KEY(gateway_id,record_id)
);
CREATE INDEX observations_sensor_time ON observations(sensor_id,observed_at);
CREATE TABLE latest_readings (
  sensor_id INTEGER PRIMARY KEY REFERENCES sensors(id),
  gateway_id TEXT NOT NULL,
  record_id TEXT NOT NULL,
  observed_at INTEGER NOT NULL,
  received_at INTEGER NOT NULL,
  payload TEXT NOT NULL CHECK(json_valid(payload)),
  FOREIGN KEY(gateway_id,record_id) REFERENCES observations(gateway_id,record_id)
);
CREATE TABLE evaluation_work (
  id INTEGER PRIMARY KEY,
  gateway_id TEXT NOT NULL,
  record_id TEXT NOT NULL,
  sensor_id INTEGER NOT NULL REFERENCES sensors(id),
  created_at INTEGER NOT NULL,
  state TEXT NOT NULL DEFAULT 'pending' CHECK(state IN ('pending','done')),
  UNIQUE(gateway_id,record_id),
  FOREIGN KEY(gateway_id,record_id) REFERENCES observations(gateway_id,record_id)
);
CREATE INDEX evaluation_pending ON evaluation_work(state,id);

-- BEFORE INSERT runs even for ON CONFLICT DO NOTHING. Conflicting immutable IDs
-- abort; byte-equivalent semantic retries are harmless. This is not SELECT-only
-- deduplication: the database primary key arbitrates concurrent writers.
CREATE TRIGGER observation_validate BEFORE INSERT ON observations BEGIN
  SELECT CASE WHEN EXISTS(SELECT 1 FROM observations WHERE gateway_id=NEW.gateway_id
    AND record_id=NEW.record_id AND content_hash<>NEW.content_hash)
    THEN RAISE(ABORT,'record_conflict') END;
  SELECT CASE WHEN NOT EXISTS(SELECT 1 FROM sensors s JOIN gateways g ON g.id=s.gateway_id
    WHERE s.id=NEW.sensor_id AND s.gateway_id=NEW.gateway_id AND s.site_id=g.site_id AND s.enabled=1 AND g.revoked_at IS NULL)
    THEN RAISE(ABORT,'sensor_not_registered') END;
END;
-- Both derived writes commit or roll back with the history insert. Duplicate
-- inserts do not run AFTER INSERT and cannot create duplicate work.
CREATE TRIGGER observation_derived AFTER INSERT ON observations BEGIN
  INSERT INTO latest_readings(sensor_id,gateway_id,record_id,observed_at,received_at,payload)
    SELECT NEW.sensor_id,NEW.gateway_id,NEW.record_id,NEW.observed_at,NEW.received_at,NEW.payload
    WHERE NEW.observed_at IS NOT NULL AND NEW.measurement_count>0
      AND (json_extract(NEW.payload,'$.temperature.count')>0 OR json_extract(NEW.payload,'$.humidity.count')>0)
    ON CONFLICT(sensor_id) DO UPDATE SET gateway_id=excluded.gateway_id,
      record_id=excluded.record_id,observed_at=excluded.observed_at,
      received_at=excluded.received_at,payload=excluded.payload
    WHERE excluded.observed_at>latest_readings.observed_at;
  INSERT INTO evaluation_work(gateway_id,record_id,sensor_id,created_at)
    VALUES(NEW.gateway_id,NEW.record_id,NEW.sensor_id,NEW.received_at);
END;
