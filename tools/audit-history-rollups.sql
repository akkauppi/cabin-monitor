-- Compare saved summaries with all retained raw observations. Use before any
-- raw-retention deletion; afterwards full equality is no longer expected.
WITH source AS (
  SELECT sensor_id,observed_at,rollup_day_start,rollup_day_end,rollup_timezone,
    measurement_count,
    json_extract(payload,'$.temperature.count') AS tc,
    json_extract(payload,'$.temperature.sum') AS ts,
    json_extract(payload,'$.temperature.min') AS tmin,
    json_extract(payload,'$.temperature.max') AS tmax,
    json_extract(payload,'$.humidity.count') AS hc,
    json_extract(payload,'$.humidity.sum') AS hs,
    json_extract(payload,'$.humidity.min') AS hmin,
    json_extract(payload,'$.humidity.max') AS hmax
  FROM observations WHERE observed_at IS NOT NULL AND measurement_count>0
), windows AS (
  SELECT sensor_id,'hour' AS period,'UTC' AS timezone,
    CAST(observed_at/3600 AS INTEGER)*3600 AS at,
    (CAST(observed_at/3600 AS INTEGER)+1)*3600 AS until,
    observed_at,measurement_count,tc,ts,tmin,tmax,hc,hs,hmin,hmax FROM source
  UNION ALL
  SELECT sensor_id,'day',rollup_timezone,rollup_day_start,rollup_day_end,
    observed_at,measurement_count,tc,ts,tmin,tmax,hc,hs,hmin,hmax FROM source
), expected AS (
  SELECT sensor_id,period,timezone,at,MAX(until) AS until,
    MIN(observed_at) AS first_at,MAX(observed_at) AS last_at,
    SUM(measurement_count) AS samples,SUM(tc) AS tc,SUM(ts) AS ts,
    MIN(tmin) AS tmin,MAX(tmax) AS tmax,SUM(hc) AS hc,SUM(hs) AS hs,
    MIN(hmin) AS hmin,MAX(hmax) AS hmax
  FROM windows GROUP BY sensor_id,period,timezone,at
)
SELECT
  (SELECT count(*) FROM observations WHERE observed_at IS NOT NULL AND rollup_day_start IS NULL) AS unaggregated_dated_records,
  (SELECT count(*) FROM expected) AS expected_buckets,
  (SELECT count(*) FROM history_rollups) AS stored_buckets,
  (SELECT count(*) FROM expected e LEFT JOIN history_rollups r
    ON r.sensor_id=e.sensor_id AND r.period=e.period AND r.timezone=e.timezone AND r.bucket_at=e.at
    WHERE r.sensor_id IS NULL OR r.bucket_end<>e.until
      OR r.first_observed_at<>e.first_at OR r.last_observed_at<>e.last_at
      OR r.samples<>e.samples OR r.temperature_count<>e.tc OR r.humidity_count<>e.hc
      OR ABS(r.temperature_sum-e.ts)>0.000001*MAX(1,ABS(e.ts))
      OR ABS(r.humidity_sum-e.hs)>0.000001*MAX(1,ABS(e.hs))
      OR r.temperature_min IS NOT e.tmin OR r.temperature_max IS NOT e.tmax
      OR r.humidity_min IS NOT e.hmin OR r.humidity_max IS NOT e.hmax
  ) AS mismatched_buckets;
