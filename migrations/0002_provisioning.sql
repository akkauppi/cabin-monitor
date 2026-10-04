PRAGMA foreign_keys = ON;

ALTER TABLE gateways ADD COLUMN interval_seconds INTEGER NOT NULL DEFAULT 300 CHECK(interval_seconds IN (60,300));
ALTER TABLE gateways ADD COLUMN configuration_revision TEXT;
ALTER TABLE sensors ADD COLUMN low_temperature_c REAL CHECK(low_temperature_c BETWEEN -80 AND 100);
ALTER TABLE sensors ADD COLUMN high_temperature_c REAL CHECK(high_temperature_c BETWEEN -80 AND 100);
ALTER TABLE sensors ADD COLUMN high_humidity_pct REAL CHECK(high_humidity_pct BETWEEN 0 AND 100);

-- Owner-created only. The placeholder gateway hash is random and discarded;
-- redemption is the sole transition that installs the device-chosen hash.
CREATE TABLE enrollments (
  token_hash TEXT PRIMARY KEY CHECK(length(token_hash)=64),
  gateway_id TEXT NOT NULL UNIQUE REFERENCES gateways(id),
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL CHECK(expires_at>created_at),
  revoked_at INTEGER,
  redeemed_at INTEGER,
  redemption_id TEXT,
  device_token_hash TEXT,
  CHECK((redeemed_at IS NULL AND redemption_id IS NULL AND device_token_hash IS NULL)
    OR (redeemed_at IS NOT NULL AND length(redemption_id)=32 AND length(device_token_hash)=64))
);
CREATE INDEX enrollments_expiry ON enrollments(expires_at);
CREATE TRIGGER enrollment_activate AFTER UPDATE OF redeemed_at ON enrollments
WHEN OLD.redeemed_at IS NULL AND NEW.redeemed_at IS NOT NULL BEGIN
  SELECT CASE WHEN NOT EXISTS(SELECT 1 FROM gateways WHERE id=NEW.gateway_id AND revoked_at IS NULL)
    THEN RAISE(ABORT,'enrollment_unavailable') END;
  UPDATE gateways SET token_hash=NEW.device_token_hash WHERE id=NEW.gateway_id;
END;

-- 256 anonymous hash-prefix slots bound attacker-controlled database growth.
-- Collisions intentionally share a quota. No IP address or secret is stored.
CREATE TABLE enrollment_rate_limits (
  slot INTEGER PRIMARY KEY CHECK(slot BETWEEN 0 AND 255),
  minute INTEGER NOT NULL,
  attempts INTEGER NOT NULL CHECK(attempts BETWEEN 1 AND 10)
);

-- The cloud is the configuration authority. Ordinary owner SQL changes also
-- invalidate cached configurations; devices cannot overwrite cloud versions.
CREATE TRIGGER configuration_sensor_insert AFTER INSERT ON sensors BEGIN
  UPDATE gateways SET config_version=config_version+1 WHERE id=NEW.gateway_id;
END;
CREATE TRIGGER configuration_sensor_delete AFTER DELETE ON sensors BEGIN
  UPDATE gateways SET config_version=config_version+1 WHERE id=OLD.gateway_id;
END;
CREATE TRIGGER configuration_sensor_update AFTER UPDATE OF gateway_id,name,display_order,enabled,low_temperature_c,high_temperature_c,high_humidity_pct ON sensors BEGIN
  UPDATE gateways SET config_version=config_version+1 WHERE id=NEW.gateway_id OR id=OLD.gateway_id;
END;
CREATE TRIGGER configuration_profile_update AFTER UPDATE OF interval_seconds ON gateways
WHEN NEW.interval_seconds<>OLD.interval_seconds BEGIN
  UPDATE gateways SET config_version=config_version+1 WHERE id=NEW.id;
END;
