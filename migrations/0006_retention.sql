PRAGMA foreign_keys = ON;

CREATE TABLE retention_state (
  site_id TEXT PRIMARY KEY REFERENCES sites(id) ON DELETE CASCADE,
  detail_before INTEGER NOT NULL DEFAULT 0,
  last_run_at INTEGER
);

-- Small receipts preserve immutable IDs after the larger payload is removed.
-- Dated receipts outlive every timestamp accepted by the 90-day replay rule.
CREATE TABLE observation_receipts (
  gateway_id TEXT NOT NULL REFERENCES gateways(id) ON DELETE CASCADE,
  record_id TEXT NOT NULL,
  content_hash TEXT NOT NULL,
  expires_at INTEGER NOT NULL,
  PRIMARY KEY(gateway_id,record_id)
) WITHOUT ROWID;
CREATE INDEX observation_receipts_expiry ON observation_receipts(expires_at);
-- Scheduled runs seek expired buckets instead of scanning years of history.
CREATE INDEX history_rollups_expiry ON history_rollups(period,bucket_end,sensor_id,timezone,bucket_at);
CREATE INDEX observations_retention ON observations(COALESCE(observed_at,window_end,received_at),sensor_id);

DROP TRIGGER observation_validate;
CREATE TRIGGER observation_validate BEFORE INSERT ON observations BEGIN
  SELECT RAISE(ABORT,'record_conflict') WHERE EXISTS(
    SELECT 1 FROM observations WHERE gateway_id=NEW.gateway_id
      AND record_id=NEW.record_id AND content_hash<>NEW.content_hash);
  SELECT RAISE(ABORT,'record_conflict') WHERE EXISTS(
    SELECT 1 FROM observation_receipts WHERE gateway_id=NEW.gateway_id
      AND record_id=NEW.record_id AND content_hash<>NEW.content_hash);
  SELECT RAISE(ABORT,'sensor_not_registered') WHERE NOT EXISTS(
    SELECT 1 FROM sensors s JOIN gateways g ON g.id=s.gateway_id
    WHERE s.id=NEW.sensor_id AND s.gateway_id=NEW.gateway_id AND s.site_id=g.site_id
      AND s.enabled=1 AND g.revoked_at IS NULL);
  SELECT RAISE(IGNORE) WHERE EXISTS(
    SELECT 1 FROM observation_receipts WHERE gateway_id=NEW.gateway_id
      AND record_id=NEW.record_id AND content_hash=NEW.content_hash);
END;

-- This transaction either removes the payload/work and keeps its replay
-- receipt, or does none of those things. Current rows remain FK-protected.
CREATE TRIGGER observation_retire BEFORE DELETE ON observations BEGIN
  INSERT INTO observation_receipts(gateway_id,record_id,content_hash,expires_at)
    VALUES(OLD.gateway_id,OLD.record_id,OLD.content_hash,
      COALESCE(OLD.window_end,OLD.received_at)+7776300)
    ON CONFLICT(gateway_id,record_id) DO NOTHING;
  DELETE FROM evaluation_work WHERE gateway_id=OLD.gateway_id AND record_id=OLD.record_id;
END;

-- Server-created calendar metadata proves that the aggregation trigger ran.
-- Recheck both saved buckets, counts, bounds and extrema before discarding a
-- detail. Missing/damaged summaries retain the source for investigation.
CREATE VIEW retention_ready AS
SELECT o.rowid AS observation_rowid FROM observations o
WHERE NOT EXISTS(SELECT 1 FROM latest_readings l
  WHERE l.sensor_id=o.sensor_id AND l.gateway_id=o.gateway_id AND l.record_id=o.record_id)
AND (
  o.observed_at IS NULL OR o.measurement_count=0
  OR (json_extract(o.payload,'$.temperature.count')=0 AND json_extract(o.payload,'$.humidity.count')=0)
  OR (o.rollup_day_start IS NOT NULL AND o.rollup_day_end>o.rollup_day_start
    AND EXISTS(SELECT 1 FROM history_rollups h WHERE h.sensor_id=o.sensor_id
      AND h.period='hour' AND h.timezone='UTC' AND h.bucket_at=CAST(o.observed_at / 3600 AS INTEGER)*3600 AND h.bucket_end=(CAST(o.observed_at / 3600 AS INTEGER)+1)*3600
      AND h.first_observed_at<=o.observed_at AND h.last_observed_at>=o.observed_at AND h.samples>=o.measurement_count
      AND h.temperature_count>=json_extract(o.payload,'$.temperature.count') AND h.humidity_count>=json_extract(o.payload,'$.humidity.count')
      AND (json_extract(o.payload,'$.temperature.count')=0 OR (h.temperature_min<=json_extract(o.payload,'$.temperature.min') AND h.temperature_max>=json_extract(o.payload,'$.temperature.max')))
      AND (json_extract(o.payload,'$.humidity.count')=0 OR (h.humidity_min<=json_extract(o.payload,'$.humidity.min') AND h.humidity_max>=json_extract(o.payload,'$.humidity.max'))))
    AND EXISTS(SELECT 1 FROM history_rollups h WHERE h.sensor_id=o.sensor_id
      AND h.period='day' AND h.timezone=o.rollup_timezone AND h.bucket_at=o.rollup_day_start AND h.bucket_end=o.rollup_day_end
      AND h.first_observed_at<=o.observed_at AND h.last_observed_at>=o.observed_at AND h.samples>=o.measurement_count
      AND h.temperature_count>=json_extract(o.payload,'$.temperature.count') AND h.humidity_count>=json_extract(o.payload,'$.humidity.count')
      AND (json_extract(o.payload,'$.temperature.count')=0 OR (h.temperature_min<=json_extract(o.payload,'$.temperature.min') AND h.temperature_max>=json_extract(o.payload,'$.temperature.max')))
      AND (json_extract(o.payload,'$.humidity.count')=0 OR (h.humidity_min<=json_extract(o.payload,'$.humidity.min') AND h.humidity_max>=json_extract(o.payload,'$.humidity.max'))))
  )
);
