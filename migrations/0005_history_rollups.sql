PRAGMA foreign_keys = ON;

-- Calendar metadata is server-derived; immutable device payloads stay unchanged.
-- Legacy rows are backfilled with guarded updates after the gateway is deployed.
ALTER TABLE observations ADD COLUMN rollup_day_start INTEGER;
ALTER TABLE observations ADD COLUMN rollup_day_end INTEGER;
ALTER TABLE observations ADD COLUMN rollup_timezone TEXT;

CREATE TABLE history_rollups (
  sensor_id INTEGER NOT NULL REFERENCES sensors(id) ON DELETE CASCADE,
  period TEXT NOT NULL CHECK(period IN ('hour','day')),
  timezone TEXT NOT NULL,
  bucket_at INTEGER NOT NULL,
  bucket_end INTEGER NOT NULL CHECK(bucket_end>bucket_at),
  first_observed_at INTEGER NOT NULL,
  last_observed_at INTEGER NOT NULL,
  samples INTEGER NOT NULL CHECK(samples>0),
  temperature_count INTEGER NOT NULL CHECK(temperature_count>=0),
  temperature_sum REAL NOT NULL,
  temperature_min REAL,
  temperature_max REAL,
  humidity_count INTEGER NOT NULL CHECK(humidity_count>=0),
  humidity_sum REAL NOT NULL,
  humidity_min REAL,
  humidity_max REAL,
  PRIMARY KEY(sensor_id,period,timezone,bucket_at)
) WITHOUT ROWID;

CREATE INDEX history_rollups_first ON history_rollups(sensor_id,first_observed_at);

-- One five-minute window belongs to the bucket of its last valid measurement.
-- The firmware does not retain the individual sample times inside that window.
CREATE VIEW observation_rollup_values(gateway_id,record_id,sensor_id,period,timezone,bucket_at,bucket_end,first_observed_at,last_observed_at,samples,temperature_count,temperature_sum,temperature_min,temperature_max,humidity_count,humidity_sum,humidity_min,humidity_max) AS
SELECT o.gateway_id,o.record_id,o.sensor_id, 'hour', 'UTC', CAST(o.observed_at / 3600 AS INTEGER)*3600, (CAST(o.observed_at / 3600 AS INTEGER)+1)*3600, o.observed_at,o.observed_at,o.measurement_count,
  json_extract(o.payload,'$.temperature.count'),json_extract(o.payload,'$.temperature.sum'),
  json_extract(o.payload,'$.temperature.min'),json_extract(o.payload,'$.temperature.max'),
  json_extract(o.payload,'$.humidity.count'),json_extract(o.payload,'$.humidity.sum'),
  json_extract(o.payload,'$.humidity.min'),json_extract(o.payload,'$.humidity.max')
FROM observations o WHERE o.observed_at IS NOT NULL AND o.measurement_count>0
  AND o.rollup_day_start IS NOT NULL AND o.rollup_day_end>o.rollup_day_start
  AND (json_extract(o.payload,'$.temperature.count')>0 OR json_extract(o.payload,'$.humidity.count')>0)
UNION ALL
SELECT o.gateway_id,o.record_id,o.sensor_id, 'day', o.rollup_timezone, o.rollup_day_start, o.rollup_day_end, o.observed_at,o.observed_at,o.measurement_count,
  json_extract(o.payload,'$.temperature.count'),json_extract(o.payload,'$.temperature.sum'),
  json_extract(o.payload,'$.temperature.min'),json_extract(o.payload,'$.temperature.max'),
  json_extract(o.payload,'$.humidity.count'),json_extract(o.payload,'$.humidity.sum'),
  json_extract(o.payload,'$.humidity.min'),json_extract(o.payload,'$.humidity.max')
FROM observations o WHERE o.observed_at IS NOT NULL AND o.measurement_count>0
  AND o.rollup_day_start IS NOT NULL AND o.rollup_day_end>o.rollup_day_start
  AND (json_extract(o.payload,'$.temperature.count')>0 OR json_extract(o.payload,'$.humidity.count')>0);

-- COALESCE handles null extrema without CASE expressions that the pinned
-- Wrangler migration splitter incorrectly treats as trigger endings.
-- These writes share the observation transaction. A duplicate insert never
-- fires AFTER INSERT; delayed windows update their original hour/day once.
CREATE TRIGGER observation_rollups_insert AFTER INSERT ON observations BEGIN
  INSERT INTO history_rollups(sensor_id,period,timezone,bucket_at,bucket_end,first_observed_at,last_observed_at,samples,temperature_count,temperature_sum,temperature_min,temperature_max,humidity_count,humidity_sum,humidity_min,humidity_max)
  SELECT sensor_id,period,timezone,bucket_at,bucket_end,first_observed_at,last_observed_at,samples,temperature_count,temperature_sum,temperature_min,temperature_max,humidity_count,humidity_sum,humidity_min,humidity_max FROM observation_rollup_values
  WHERE gateway_id=NEW.gateway_id AND record_id=NEW.record_id
  ON CONFLICT(sensor_id,period,timezone,bucket_at) DO UPDATE SET
  first_observed_at=MIN(first_observed_at,excluded.first_observed_at),
  last_observed_at=MAX(last_observed_at,excluded.last_observed_at),
  samples=samples+excluded.samples,
  temperature_count=temperature_count+excluded.temperature_count,
  temperature_sum=temperature_sum+excluded.temperature_sum,
  temperature_min=COALESCE(MIN(temperature_min,excluded.temperature_min),temperature_min,excluded.temperature_min),
  temperature_max=COALESCE(MAX(temperature_max,excluded.temperature_max),temperature_max,excluded.temperature_max),
  humidity_count=humidity_count+excluded.humidity_count,
  humidity_sum=humidity_sum+excluded.humidity_sum,
  humidity_min=COALESCE(MIN(humidity_min,excluded.humidity_min),humidity_min,excluded.humidity_min),
  humidity_max=COALESCE(MAX(humidity_max,excluded.humidity_max),humidity_max,excluded.humidity_max);
END;

-- Resumable one-time backfill: only the transition from NULL can contribute.
CREATE TRIGGER observation_rollups_backfill AFTER UPDATE OF rollup_day_start ON observations
WHEN OLD.rollup_day_start IS NULL AND NEW.rollup_day_start IS NOT NULL BEGIN
  INSERT INTO history_rollups(sensor_id,period,timezone,bucket_at,bucket_end,first_observed_at,last_observed_at,samples,temperature_count,temperature_sum,temperature_min,temperature_max,humidity_count,humidity_sum,humidity_min,humidity_max)
  SELECT sensor_id,period,timezone,bucket_at,bucket_end,first_observed_at,last_observed_at,samples,temperature_count,temperature_sum,temperature_min,temperature_max,humidity_count,humidity_sum,humidity_min,humidity_max FROM observation_rollup_values
  WHERE gateway_id=NEW.gateway_id AND record_id=NEW.record_id
  ON CONFLICT(sensor_id,period,timezone,bucket_at) DO UPDATE SET
  first_observed_at=MIN(first_observed_at,excluded.first_observed_at),
  last_observed_at=MAX(last_observed_at,excluded.last_observed_at),
  samples=samples+excluded.samples,
  temperature_count=temperature_count+excluded.temperature_count,
  temperature_sum=temperature_sum+excluded.temperature_sum,
  temperature_min=COALESCE(MIN(temperature_min,excluded.temperature_min),temperature_min,excluded.temperature_min),
  temperature_max=COALESCE(MAX(temperature_max,excluded.temperature_max),temperature_max,excluded.temperature_max),
  humidity_count=humidity_count+excluded.humidity_count,
  humidity_sum=humidity_sum+excluded.humidity_sum,
  humidity_min=COALESCE(MIN(humidity_min,excluded.humidity_min),humidity_min,excluded.humidity_min),
  humidity_max=COALESCE(MAX(humidity_max,excluded.humidity_max),humidity_max,excluded.humidity_max);
END;
