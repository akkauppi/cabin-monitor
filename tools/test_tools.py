#!/usr/bin/env python3
"""Credential generation, deterministic simulation, and separate restore tests."""
import importlib.util
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ToolsTest(unittest.TestCase):
    def test_cloud_config_accepts_real_jsonc_templates_without_deploying(self):
        with tempfile.TemporaryDirectory() as directory:
            command = ["node", "tools/configure-cloud.mjs", "--output", directory,
                       "--database-id", "00000000-0000-4000-8000-000000000001",
                       "--hostname", "cabin-dashboard.example.workers.dev",
                       "--issuer", "https://example.cloudflareaccess.com",
                       "--audience", "a" * 64, "--site-id", "cabin",
                       "--family-hostname", "cabin-family.example.workers.dev"]
            subprocess.run(command, cwd=ROOT, check=True, capture_output=True)
            for app in ["dashboard", "gateway-api", "family"]:
                path = Path(directory) / f"{app}.wrangler.json"
                config = json.loads(path.read_text())
                self.assertEqual(config["d1_databases"][0]["database_id"],
                                 "00000000-0000-4000-8000-000000000001")
                self.assertFalse(config["preview_urls"])
                self.assertTrue(Path(config["main"]).is_absolute())
                if os.name != "nt":
                    self.assertEqual(path.stat().st_mode & 0o777, 0o600)
                if app == "dashboard":
                    self.assertTrue(config["assets"]["run_worker_first"])
                    self.assertEqual(config["vars"]["ACCESS_AUD"], "a" * 64)
                    self.assertEqual(config["vars"]["SITE_ID"], "cabin")
                    self.assertEqual(config["vars"]["FAMILY_ORIGIN"], "https://cabin-family.example.workers.dev")
                else:
                    self.assertNotIn("ACCESS_AUD", config.get("vars", {}))
                    if app == "family":
                        self.assertEqual(config["vars"]["FAMILY_HOSTNAME"], "cabin-family.example.workers.dev")
                        self.assertTrue(config["assets"]["run_worker_first"])

    def test_seed_is_private_repeatable_and_applies_twice(self):
        with tempfile.TemporaryDirectory() as directory:
            command = ["node", "tools/seed.mjs", "--output", directory, "--site-name", "O'Brien's synthetic cabin"]
            first = subprocess.run(command, cwd=ROOT, check=True, text=True, capture_output=True)
            token_path = Path(directory) / "gateway-token"
            token = token_path.read_text().strip()
            self.assertEqual(len(token), 43)
            self.assertNotIn(token, first.stdout)
            if os.name != "nt":
                self.assertEqual(token_path.stat().st_mode & 0o777, 0o600)
            db = sqlite3.connect(Path(directory) / "source.sqlite3")
            for migration in sorted((ROOT / "migrations").glob("*.sql")):
                db.executescript(migration.read_text())
            db.executescript((Path(directory) / "seed.sql").read_text())
            subprocess.run(command, cwd=ROOT, check=True, capture_output=True)
            self.assertEqual(token_path.read_text().strip(), token)
            db.executescript((Path(directory) / "seed.sql").read_text())
            self.assertEqual(db.execute("SELECT count(*) FROM sensors").fetchone()[0], 5)
            self.assertEqual(db.execute("SELECT name FROM sites").fetchone()[0], "O'Brien's synthetic cabin")
            record = json.loads((ROOT / "packages/contracts/fixtures/ingest-v1.json").read_text())["records"][0]
            db.execute("INSERT INTO observations(gateway_id,record_id,sensor_id,content_hash,window_start,window_end,observed_at,last_packet_at,received_at,clock_quality,measurement_count,payload) VALUES('gateway-demo',?,1,?,?,?,?,?,?,'synchronized',1,?)", (record["record_id"], "b" * 64, record["window_start"], record["window_end"], record["last_measurement_at"], record["last_packet_at"], record["window_end"], json.dumps(record)))
            from datetime import datetime, timedelta
            from zoneinfo import ZoneInfo
            day = datetime.fromtimestamp(record["last_measurement_at"], ZoneInfo("Europe/Helsinki")).replace(hour=0, minute=0, second=0, microsecond=0)
            db.execute("UPDATE observations SET rollup_day_start=?,rollup_day_end=?,rollup_timezone='Europe/Helsinki'", (int(day.timestamp()), int((day + timedelta(days=1)).timestamp())))
            self.assertEqual(db.execute("SELECT count(*) FROM history_rollups").fetchone()[0], 2)
            db.commit()
            db.close()
            spec = importlib.util.spec_from_file_location("backup", ROOT / "tools/verify-backup.py")
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            result = module.verify(Path(directory).resolve() / "source.sqlite3")
            self.assertEqual(result["result"], "pass")
            self.assertEqual(result["tables"]["observations"]["rows"], 1)
            self.assertEqual(result["tables"]["latest_readings"]["rows"], 1)
            self.assertEqual(result["tables"]["evaluation_work"]["rows"], 1)
            self.assertEqual(result["tables"]["history_rollups"]["rows"], 2)

    def test_site_only_and_single_use_enrollment_files(self):
        with tempfile.TemporaryDirectory() as directory:
            site = Path(directory) / "site"
            enrollment = Path(directory) / "enrollment"
            subprocess.run(["node", "tools/seed.mjs", "--site-only", "--output", str(site)],
                           cwd=ROOT, check=True, capture_output=True)
            self.assertFalse((site / "gateway-token").exists())
            db = sqlite3.connect(":memory:")
            for migration in sorted((ROOT / "migrations").glob("*.sql")):
                db.executescript(migration.read_text())
            db.executescript((site / "site.sql").read_text())
            self.assertEqual(db.execute("SELECT count(*) FROM user_roles").fetchone()[0], 2)
            self.assertEqual(db.execute("SELECT count(*) FROM gateways").fetchone()[0], 0)
            self.assertEqual(db.execute("SELECT count(*) FROM sensors").fetchone()[0], 0)
            command = ["node", "tools/enrollment.mjs", "--site-id", "site-demo",
                       "--gateway-id", "new-bridge", "--output", str(enrollment)]
            result = subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True)
            token = (enrollment / "enrollment-token").read_text().strip()
            self.assertEqual(len(token), 43)
            self.assertNotIn(token, result.stdout)
            self.assertNotIn(token, (enrollment / "enrollment.sql").read_text())
            db.executescript((enrollment / "enrollment.sql").read_text())
            self.assertEqual(db.execute("SELECT count(*) FROM enrollments").fetchone()[0], 1)
            self.assertEqual(db.execute("SELECT count(*) FROM sensors").fetchone()[0], 0)
            if os.name != "nt":
                for name in ["enrollment-token", "enrollment.sql", "registration.json"]:
                    self.assertEqual((enrollment / name).stat().st_mode & 0o777, 0o600)
            retry = subprocess.run(command, cwd=ROOT, capture_output=True)
            self.assertNotEqual(retry.returncode, 0)
            self.assertEqual((enrollment / "enrollment-token").read_text().strip(), token)
            db.close()

    def test_seed_rejects_unbounded_sensor_registration(self):
        with tempfile.TemporaryDirectory() as directory:
            completed = subprocess.run(["node", "tools/seed.mjs", "--output", directory, "--sensors", "CBB8334C884F,CBB8334C884F"], cwd=ROOT, capture_output=True)
            self.assertNotEqual(completed.returncode, 0)
            self.assertFalse((Path(directory) / "gateway-token").exists())

    def test_simulator_is_deterministic_and_backfill_current_first(self):
        command = ["node", "tools/simulate.mjs", "--print-only", "--seed", "42", "--start", "2026-10-02T12:00:00Z", "--windows", "3", "--scenario", "backfill"]
        first = subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True).stdout
        second = subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True).stdout
        self.assertEqual(first, second)
        batches = [json.loads(line) for line in first.splitlines()]
        self.assertEqual(len(batches), 3)
        self.assertEqual([batch["queue_depth"] for batch in batches], [15, 10, 5])
        self.assertEqual(batches[0]["records"][0]["window_end"] - batches[0]["records"][0]["window_start"], 300)
        self.assertGreater(batches[0]["records"][0]["last_measurement_at"], batches[1]["records"][0]["last_measurement_at"])
        self.assertGreater(batches[0]["records"][0]["latest"]["temperature_c"], 10)
        self.assertLess(batches[1]["records"][0]["latest"]["temperature_c"], 0)
        self.assertEqual(len({r["record_id"] for b in batches for r in b["records"]}), 15)


if __name__ == "__main__":
    unittest.main(verbosity=2)
