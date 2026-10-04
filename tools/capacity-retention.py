#!/usr/bin/env python3
"""Build the complete retained data set for five sensors in real SQLite.

Unlike a per-day extrapolation this loads all retained detail, evaluation work,
90-day replay receipts, five years of hours and ten years of local days.
Synthetic data only; no production access. Uses maximum-length gateway IDs and
random immutable IDs to avoid assuming unusually dense sequential indexes.
"""
import argparse
from datetime import datetime, timedelta
from zoneinfo import ZoneInfo
import hashlib
import json
from pathlib import Path
import random
import sqlite3
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
DAY = 86400


def measure(interval=300, check_sql=None):
    started = time.monotonic()
    rng = random.Random(42)
    now = int(datetime(2037, 1, 1, tzinfo=ZoneInfo('UTC')).timestamp())
    raw_days = 7 if interval == 60 else 30
    sensors = 5
    gateway = 'g' * 64
    migrations = sorted((ROOT / 'migrations').glob('*.sql'))
    template = json.loads((ROOT / 'packages/contracts/fixtures/ingest-v1.json').read_text())['records'][0]
    with tempfile.TemporaryDirectory(prefix='cabin-retention-capacity-') as directory:
        path = Path(directory) / 'retained.sqlite3'
        db = sqlite3.connect(path)
        for migration in migrations:
            db.executescript(migration.read_text())
        db.execute("INSERT INTO sites(id,name) VALUES('capacity','Synthetic capacity')")
        db.execute("INSERT INTO gateways(id,site_id,token_hash,interval_seconds) VALUES(?,'capacity',?,?)", (gateway, '0' * 64, interval))
        for sensor in range(1, sensors + 1):
            db.execute("INSERT INTO sensors(id,site_id,gateway_id,external_id,name) VALUES(?,'capacity',?,?,?)", (sensor, gateway, f'CBB8334C{sensor:04X}', f'Synthetic {sensor}'))
        db.commit()
        baseline = path.stat().st_size
        sql = '''INSERT INTO observations(gateway_id,record_id,sensor_id,content_hash,window_start,window_end,observed_at,last_packet_at,received_at,clock_quality,measurement_count,payload,rollup_day_start,rollup_day_end,rollup_timezone)
        VALUES(?,?,?,?,?,?,?,?,?,'synchronized',?,?,?,?, 'Europe/Helsinki')'''
        tz = ZoneInfo('Europe/Helsinki')
        for start in range(now - raw_days * DAY, now, interval):
            local = datetime.fromtimestamp(start, tz).replace(hour=0, minute=0, second=0, microsecond=0)
            for sensor in range(1, sensors + 1):
                record_id = hashlib.sha256(f'raw:{start}:{sensor}'.encode()).hexdigest()[:32]
                temperature = round(-12 + rng.random() * 40, 5)
                humidity = round(30 + rng.random() * 50, 5)
                count = interval
                record = {**template, 'record_id': record_id, 'sensor_id': f'CBB8334C{sensor:04X}', 'window_start': start, 'window_end': start + interval, 'last_measurement_at': start + interval - 2, 'last_packet_at': start + interval - 1, 'monotonic_start_ms': 123456789000, 'monotonic_end_ms': 123456789000 + interval * 1000, 'measurement_count': count,
                          'latest': {**template['latest'], 'temperature_c': temperature, 'humidity_pct': humidity},
                          'temperature': {'count': count, 'sum': temperature * count, 'min': temperature - .2, 'max': temperature + .2},
                          'humidity': {'count': count, 'sum': humidity * count, 'min': humidity - .2, 'max': humidity + .2}}
                payload = json.dumps(record, separators=(',', ':'), sort_keys=True)
                db.execute(sql, (gateway, record_id, sensor, hashlib.sha256(payload.encode()).hexdigest(), start, start + interval, start + interval - 2, start + interval - 1, start + interval, count, payload, int(local.timestamp()), int((local + timedelta(days=1)).timestamp())))
            if start % DAY == 0:
                db.commit()
        db.commit()
        # Retired payloads leave a compact key/hash until their original
        # timestamp is outside the replay window. Include a full extra day.
        for start in range(now - 91 * DAY, now - raw_days * DAY, interval):
            for sensor in range(1, sensors + 1):
                record_id = hashlib.sha256(f'receipt:{start}:{sensor}'.encode()).hexdigest()[:32]
                db.execute('INSERT INTO observation_receipts VALUES(?,?,?,?)', (gateway, record_id, hashlib.sha256(record_id.encode()).hexdigest(), start + 90 * DAY + interval + 300))
            if start % DAY == 0:
                db.commit()
        db.commit()
        # Full horizon, not just the few days represented by raw observations.
        # Shuffled insertion reflects nonsequential replay and page fragmentation.
        for period, length, horizon, timezone in [('hour', 3600, 5 * 366 * 24 + 1, 'UTC'), ('day', DAY, 10 * 366 + 1, 'Europe/Helsinki')]:
            offsets = list(range(horizon))
            rng.shuffle(offsets)
            for offset in offsets:
                end = now - offset * length
                if period == 'day':
                    local = datetime.fromtimestamp(end, tz).replace(hour=0, minute=0, second=0, microsecond=0)
                    start, end = int(local.timestamp()), int((local + timedelta(days=1)).timestamp())
                else:
                    start = end - length
                for sensor in range(1, sensors + 1):
                    temperature, humidity = rng.random() * 20, rng.random() * 100
                    samples = length
                    db.execute('INSERT OR IGNORE INTO history_rollups VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)', (sensor, period, timezone, start, end, start + 1, end - 1, samples, samples, temperature * samples, temperature - 10, temperature + 10, samples, humidity * samples, max(0, humidity - 10), min(100, humidity + 10)))
            db.commit()
        db.execute('ANALYZE')
        db.commit()
        assert db.execute('PRAGMA integrity_check').fetchone()[0] == 'ok'
        assert not db.execute('PRAGMA foreign_key_check').fetchall()
        rows = {table: db.execute(f'SELECT count(*) FROM {table}').fetchone()[0] for table in ['observations', 'evaluation_work', 'observation_receipts']}
        for period in ['hour', 'day']:
            rows[period + '_summaries'] = db.execute('SELECT count(*) FROM history_rollups WHERE period=?', (period,)).fetchone()[0]
        sizes = {name: size for name, size in db.execute('SELECT name,sum(pgsize) FROM dbstat GROUP BY name')}
        size = path.stat().st_size
        checks = {}
        if check_sql:
            for label, statements in json.loads(Path(check_sql).read_text()).items():
                checks[label] = []
                db.execute('SAVEPOINT capacity_check')
                for statement in statements:
                    check_started = time.monotonic()
                    params = statement['params']
                    rows_result = db.execute(statement['sql'], params).fetchall()
                    checks[label].append({'sql': statement['sql'], 'elapsed_ms': round((time.monotonic() - check_started) * 1000, 2), 'returned_rows': len(rows_result), 'query_plan': [row[3] for row in db.execute('EXPLAIN QUERY PLAN ' + statement['sql'], params)]})
                db.execute('ROLLBACK TO capacity_check')
                db.execute('RELEASE capacity_check')
        result = {
            'environment': 'local Python SQLite; complete retained synthetic data set, not remote D1 billing',
            'sqlite_version': sqlite3.sqlite_version, 'seed': 42, 'sensor_count': sensors, 'interval_seconds': interval,
            'policy': {'detail_days': raw_days, 'hourly_days': 5 * 366, 'daily_days': 10 * 366, 'replay_days': 90},
            'size_bytes': size, 'baseline_bytes': baseline, 'rows': rows, 'table_and_index_bytes': sizes,
            'free_database_limit_bytes': 500_000_000, 'planning_ceiling_bytes': 350_000_000,
            'fits_with_30_percent_headroom': size <= 350_000_000,
            'remaining_bytes': 500_000_000 - size,
            'schema_migrations': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in migrations},
            'elapsed_seconds': round(time.monotonic() - started, 2),
            'full_horizon_query_checks': checks,
            'limitations': ['D1 storage accounting and future fragmentation can differ.', 'Includes unprocessed evaluation work, indexes and one extra day of replay receipts.', 'Maximum-length gateway ID and shuffled summary/random record keys; measurement payloads are representative, not the protocol maximum.', 'No photos or floor plans stored in D1. Unknown-time diagnostics share the bounded receipt lifetime; they never contribute to dated summaries.', 'Storage capacity only; a one-minute profile also increases Cloudflare daily read/write usage.'],
        }
        db.close()
        return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--interval', type=int, choices=[60, 300], default=300)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--check-sql', type=Path, help='Optional JSON of captured real cleanup/preview statements for query-plan and timing checks')
    args = parser.parse_args()
    result = measure(args.interval, args.check_sql)
    encoded = json.dumps(result, indent=2) + '\n'
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded)
    print(encoded, end='')
