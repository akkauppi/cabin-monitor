#!/usr/bin/env python3
"""Measure the current migrated SQLite schema; never represents cloud billing measurements."""
import argparse
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo
import hashlib
import json
import math
from pathlib import Path
import random
import sqlite3
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def measure(days=7, sensors=4, interval=300, raw_days=30):
    rng = random.Random(42)
    with tempfile.TemporaryDirectory(prefix="cabin-capacity-") as directory:
        path = Path(directory) / "capacity.sqlite3"
        db = sqlite3.connect(path)
        for migration in sorted((ROOT / "migrations").glob("*.sql")):
            db.executescript(migration.read_text())
        db.execute("INSERT INTO sites(id,name) VALUES('site-capacity','Synthetic capacity measurement')")
        db.execute("INSERT INTO gateways(id,site_id,token_hash) VALUES('gateway-capacity','site-capacity',?)", ("0" * 64,))
        for i in range(sensors):
            db.execute("INSERT INTO sensors(id,site_id,gateway_id,external_id,name,display_order) VALUES(?,'site-capacity','gateway-capacity',?,?,?)", (i + 1, f"CBB8334C{i:04X}", f"Synthetic {i + 1}", i))
        db.commit()
        baseline = path.stat().st_size
        insert = """INSERT INTO observations(gateway_id,record_id,sensor_id,content_hash,window_start,window_end,observed_at,last_packet_at,received_at,clock_quality,measurement_count,payload,rollup_day_start,rollup_day_end,rollup_timezone)
          VALUES('gateway-capacity',?,?,?,?,?,?,?,?,'synchronized',1,?,?,?,'Europe/Helsinki')"""
        template = json.loads((ROOT / "packages/contracts/fixtures/ingest-v1.json").read_text())["records"][0]
        windows = math.ceil(days * 86400 / interval)
        started = time.monotonic()
        for window in range(windows):
            start = 1790812800 + window * interval
            local_day = datetime.fromtimestamp(start + interval - 2, ZoneInfo("Europe/Helsinki")).replace(hour=0, minute=0, second=0, microsecond=0)
            day_start = int(local_day.timestamp())
            day_end = int((local_day + timedelta(days=1)).timestamp())
            for sensor in range(1, sensors + 1):
                sequence = window * sensors + sensor
                record_id = f"{sequence:032x}"
                temp = round(15 + rng.random() * 10, 3)
                humidity = round(40 + rng.random() * 20, 3)
                record = {**template, "record_id": record_id, "sensor_id": f"CBB8334C{sensor - 1:04X}", "window_start": start, "window_end": start + interval, "last_measurement_at": start + interval - 2, "last_packet_at": start + interval - 1, "monotonic_start_ms": window * interval * 1000, "monotonic_end_ms": (window + 1) * interval * 1000, "latest": {**template["latest"], "temperature_c": temp, "humidity_pct": humidity, "sequence": window % 65535}, "temperature": {"count": 1, "sum": temp, "min": temp, "max": temp}, "humidity": {"count": 1, "sum": humidity, "min": humidity, "max": humidity}}
                payload = json.dumps(record, sort_keys=True, separators=(",", ":"))
                db.execute(insert, (record_id, sensor, hashlib.sha256(payload.encode()).hexdigest(), start, start + interval, start + interval - 2, start + interval - 1, start + interval, payload, day_start, day_end))
            if window % 1440 == 1439:
                db.commit()
        db.commit()
        db.execute("ANALYZE")
        db.commit()
        count = db.execute("SELECT count(*) FROM observations").fetchone()[0]
        plans = {}
        for name, sql, parameters in [
            ("sensor_history", "SELECT payload FROM observations WHERE sensor_id=? AND observed_at>=? AND observed_at<? ORDER BY observed_at LIMIT 1440", (1, 1790812800, 1790899200)),
            ("current_state", "SELECT s.name,l.observed_at,l.payload FROM sensors s LEFT JOIN latest_readings l ON l.sensor_id=s.id WHERE s.site_id=? ORDER BY s.display_order", ("site-capacity",)),
            ("pending_work", "SELECT id FROM evaluation_work WHERE state='pending' ORDER BY id LIMIT 20", ()),
        ]:
            plans[name] = [row[3] for row in db.execute("EXPLAIN QUERY PLAN " + sql, parameters)]
        size = path.stat().st_size
        bytes_per_row = (size - baseline) / count
        projected_90 = baseline + bytes_per_row * sensors * 90 * 86400 / interval
        projected = baseline + bytes_per_row * sensors * raw_days * 86400 / interval
        result = {
            "environment": "local Python sqlite3, not remote D1",
            "sqlite_version": sqlite3.sqlite_version,
            "seed": 42,
            "schema_migrations": {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted((ROOT / "migrations").glob("*.sql"))},
            "days_loaded": days,
            "sensor_count": sensors,
            "interval_seconds": interval,
            "history_rows": count,
            "evaluation_rows": db.execute("SELECT count(*) FROM evaluation_work").fetchone()[0],
            "size_bytes": size,
            "baseline_bytes": baseline,
            "bytes_per_observation_including_indexes_and_pending_work": round(bytes_per_row, 2),
            "raw_retention_days": raw_days,
            "projected_raw_retention_bytes": round(projected),
            "projected_90_day_bytes": round(projected_90),
            "free_database_planning_limit_bytes": 500_000_000,
            "target_headroom_fraction": 0.30,
            "fits_raw_retention_with_headroom": projected <= 350_000_000,
            "fits_90_days_with_headroom": projected_90 <= 350_000_000,
            "policy_hourly_retention_years": 5,
            "policy_daily_retention_years": 10,
            "hourly_rows": db.execute("SELECT count(*) FROM history_rollups WHERE period='hour'").fetchone()[0],
            "daily_rows": db.execute("SELECT count(*) FROM history_rollups WHERE period='day'").fetchone()[0],
            "aggregate_storage_bytes": db.execute("SELECT sum(pgsize) FROM dbstat WHERE name IN ('history_rollups','history_rollups_first')").fetchone()[0],
            "elapsed_seconds": round(time.monotonic() - started, 3),
            "query_plans": plans,
            "remote_rows_read": None,
            "remote_rows_written": None,
            "remote_worker_cpu_ms": None,
            "limitations": ["Linear projection from loaded data, including unprocessed evaluation work", "Includes summaries for the loaded period only, not a five-/ten-year aggregate horizon; floor-plan assets remain additional", "SQLite page allocation differs from Cloudflare storage accounting", "This short-run model does not execute cleanup; use capacity-retention.py for the complete retained horizon"],
        }
        db.close()
        return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--days", type=int, default=7)
    parser.add_argument("--sensors", type=int, choices=range(1, 6), default=4)
    parser.add_argument("--interval", type=int, choices=(60, 300), default=300)
    parser.add_argument("--raw-days", type=int, default=30, help="Detail days for this unpruned linear projection; use capacity-retention.py for the enforced policy")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if not 1 <= args.days <= 90:
        parser.error("days must be 1–90")
    if not 1 <= args.raw_days <= 90:
        parser.error("raw-days must be 1–90")
    result = measure(args.days, args.sensors, args.interval, args.raw_days)
    encoded = json.dumps(result, indent=2) + "\n"
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded)
    print(encoded, end="")
