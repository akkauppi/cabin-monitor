#!/usr/bin/env python3
"""Serial fault/protocol tests; no USB device or cloud account is accessed."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import tempfile
import unittest

SPEC = importlib.util.spec_from_file_location("s3_bench", Path(__file__).with_name("s3-bench.py"))
bench = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bench)

FIRST = "CBB8334C884F"
SECOND = "CBB8334C8850"


def sensor(sensor_id=FIRST, *, age=10, packets=2, measurement_age=15):
    return {"sensor_id": sensor_id, "temperature_c": -5.2, "humidity_pct": 53.49,
            "rssi_dbm": -80, "last_packet_age_ms": age, "packet_count": packets,
            "last_measurement_age_ms": measurement_age, "measurement_count": 1}


def wire(message):
    return b"CABIN " + json.dumps(message).encode() + b"\r\n"


class Clock:
    def __init__(self):
        self.now = 0

    def __call__(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class Serial:
    def __init__(self, clock, callback):
        self.clock = clock
        self.callback = callback
        self.pending = bytearray()
        self.commands = []

    def write(self, command):
        byte_count = len(command)
        command = command.decode("utf-8").rstrip("\n")
        self.commands.append(command)
        self.pending.extend(self.callback(command))
        return byte_count

    def flush(self):
        pass

    def read(self, size):
        self.clock.sleep(0.02)
        result = bytes(self.pending[:size])
        del self.pending[:size]
        return result


class BenchTest(unittest.TestCase):
    def run_fixture(self, arguments, callback):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        output = Path(directory.name) / "private" / "report.json"
        args = bench.parse_args(["--port", "/dev/SYNTHETIC", "--output", str(output), *arguments])
        clock = Clock()
        port = Serial(clock, callback)
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            code = bench.run_session(args, port, clock, clock.sleep)
        return code, port, json.loads(output.read_text()), output

    @staticmethod
    def status():
        return wire({"kind": "status", "mode": "local", "registered_count": 2,
                     "queue_depth": 0, "boot_id": "synthetic", "uptime_ms": 100})

    def test_default_only_requests_status_and_report_is_private(self):
        code, port, report, output = self.run_fixture([], lambda _: self.status())
        self.assertEqual(code, 0)
        self.assertEqual(port.commands, ["STATUS"])
        self.assertEqual(report["result"], "commands_completed")
        self.assertEqual(report["heard_sensor_count"], 0)
        if os.name != "nt":
            self.assertEqual(output.stat().st_mode & 0o777, 0o600)

    def test_noise_truncation_oversize_and_non_json_do_not_become_sensor_evidence(self):
        decoder = bench.LineDecoder()
        self.assertEqual(decoder.feed(b"I (3) boot: hello\nCABIN {\"kind\":"), [])
        self.assertEqual(decoder.feed(b"\"status\"}\r\n"), [{"kind": "status"}])
        self.assertEqual(decoder.feed(b"CABIN " + b"x" * 9000 + b"\n"), [])
        self.assertEqual(decoder.feed(b"CABIN {\"kind\":\"status\",\"n\":NaN}\nCABIN {bad}\n"), [])
        self.assertEqual(decoder.oversized_lines, 1)
        self.assertEqual(decoder.invalid_messages, 2)
        self.assertEqual(decoder.feed(wire({"kind": "status"})), [{"kind": "status"}])

    def test_scan_hears_two_but_never_registers_and_keeps_nulls(self):
        def callback(command):
            if command == "STATUS":
                return self.status()
            if command == "DISCOVER 12":
                return wire({"kind": "ok", "operation": "DISCOVER"})
            self.assertEqual(command, "CANDIDATES")
            first = sensor()
            first["temperature_c"] = None
            return wire({"kind": "candidates", "sensors": [first, sensor(SECOND)]})
        code, port, report, _ = self.run_fixture(["--scan", "12", "--expect-sensors", "2"], callback)
        self.assertEqual(code, 0)
        self.assertEqual(report["heard_sensor_count"], 2)
        self.assertEqual(port.commands.count("CANDIDATES"), 3)
        self.assertFalse(any(command.startswith(("LOCAL", "REGISTER")) for command in port.commands))
        self.assertIsNone(report["latest"]["candidates"]["sensors"][0]["temperature_c"])

    def test_monitor_does_not_count_configured_but_unheard_or_stale_ids(self):
        def callback(command):
            if command == "STATUS":
                return self.status()
            return wire({"kind": "readings", "sensors": [sensor(age=None, packets=0),
                                                           sensor(SECOND, age=300001)]})
        code, _, report, _ = self.run_fixture(["--monitor", "1", "--expect-sensors", "2"], callback)
        self.assertEqual(code, 3)
        self.assertEqual(report["heard_sensor_count"], 0)
        self.assertEqual(report["result"], "insufficient_sensor_evidence")

    def test_actual_readings_without_counters_still_prove_packet_reception(self):
        def callback(command):
            if command == "STATUS":
                return self.status()
            reading = sensor()
            del reading["packet_count"]
            del reading["measurement_count"]
            return wire({"kind": "readings", "sensors": [reading]})
        code, _, report, _ = self.run_fixture(["--monitor", "1", "--expect-sensors", "1"], callback)
        self.assertEqual(code, 0)
        self.assertEqual(report["heard_sensor_count"], 1)

    def test_explicit_register_preserves_name_and_requires_matching_operation(self):
        def callback(command):
            if command == "STATUS":
                return self.status()
            operation = command.split()[0]
            return wire({"kind": "ok", "operation": "OTHER"}) + wire({"kind": "ok", "operation": operation})
        code, port, _, _ = self.run_fixture(["--local", "--register", f"{FIRST}:Sisällä pohjoinen"], callback)
        self.assertEqual(code, 0)
        self.assertIn(f"REGISTER {FIRST} Sisällä pohjoinen", port.commands)

    def test_cloud_mode_rejection_stops_before_any_registration(self):
        def callback(command):
            if command == "STATUS":
                return self.status()
            return wire({"kind": "error", "code": "cloud_managed", "message": "Cloud gateway cannot enter local mode"})
        code, port, report, _ = self.run_fixture(["--local", "--register", f"{FIRST}:Outside"], callback)
        self.assertEqual(code, 2)
        self.assertEqual(port.commands, ["STATUS", "LOCAL"])
        self.assertIn("cloud_managed", report["errors"][0])

    def test_lost_ack_is_not_retried_and_cannot_be_claimed_as_success(self):
        code, port, report, _ = self.run_fixture(["--local"], lambda command: self.status() if command == "STATUS" else b"")
        self.assertEqual(code, 2)
        self.assertEqual(port.commands.count("LOCAL"), 1)
        self.assertEqual(report["result"], "error")

    def test_report_drops_arbitrary_device_fields_and_bounds_samples(self):
        memory = {"free_internal_heap_bytes": 4096, "minimum_free_internal_heap_bytes": 2048,
                  "largest_internal_block_bytes": 3072, "acquisition_stack_free_bytes": 1024,
                  "display_stack_free_bytes": 768, "upload_stack_free_bytes": 2048,
                  "maintenance_stack_free_bytes": 512, "usb_stack_free_bytes": 1536}
        with tempfile.TemporaryDirectory() as directory:
            report = bench.Report("/dev/SYNTHETIC", Path(directory) / "report.json")
            for _ in range(1005):
                report.observe({"kind": "status", "mode": "local", "password": "DO_NOT_COPY", **memory})
            report.write()
            text = report.output.read_text()
            self.assertNotIn("DO_NOT_COPY", text)
            data = json.loads(text)
            self.assertEqual(data["omitted_older_samples"], 5)
            self.assertEqual(len(data["samples"]), 1000)
            for field, expected in memory.items():
                self.assertEqual(data["latest"]["status"][field], expected)

    def test_invalid_counts_nested_fields_and_duplicate_ids_fail_closed(self):
        for message in [
            {"kind": "readings", "sensors": [sensor(), sensor()]},
            {"kind": "readings", "sensors": [{"sensor_id": "not-a-tag"}]},
            {"kind": "status", "uptime_ms": {"nested": "wrong"}},
            {"kind": "status", "uptime_ms": 10 ** 1000},
        ]:
            with self.assertRaises(bench.BenchError):
                bench.sanitize(message)

    def test_injection_and_unbounded_cli_arguments_are_rejected(self):
        for arguments in [["--scan", "301"], ["--monitor", "86401"],
                          ["--register", f"{FIRST}:Outside\nLOCAL"],
                          ["--register", f"{FIRST}:A", "--register", f"{FIRST}:B"],
                          ["--expect-sensors", "2"], ["--setup", "private.json", "--monitor", "10"]]:
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                bench.parse_args(["--port", "/dev/SYNTHETIC", *arguments])

    def test_setup_sends_private_json_once_and_redacts_report_even_on_lost_ack(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "setup.json"
            values = {"mode": "cloud", "ssid": "Synthetic private network", "password": "private-password",
                      "endpoint": "https://synthetic-gateway.example", "enrollment": "S" * 43}
            path.write_text(json.dumps(values))
            path.chmod(0o600)
            for reply, expected in [(wire({"kind": "ok", "operation": "SETUP"}), 0), (b"", 2)]:
                def callback(command):
                    if command == "STATUS": return self.status()
                    self.assertTrue(command.startswith("SETUP "))
                    self.assertEqual(json.loads(command[6:]), values)
                    return reply
                code, port, report, _ = self.run_fixture(["--setup", str(path)], callback)
                self.assertEqual(code, expected)
                self.assertEqual(len(port.commands), 2)
                self.assertEqual(report["commands"][1]["command"], "SETUP [redacted]")
                for key in ["ssid", "password", "endpoint", "enrollment"]:
                    self.assertNotIn(values[key], json.dumps(report))

    def test_bad_setup_file_cannot_send_mutation_or_leak_source(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "setup.json"
            for source in ['secret-malformed-json', '{"password":"secret-value","password":"duplicate"}']:
                path.write_text(source)
                path.chmod(0o600)
                code, port, report, _ = self.run_fixture(["--setup", str(path)], lambda _: self.status())
                self.assertEqual(code, 2)
                self.assertEqual(port.commands, ["STATUS"])
                self.assertNotIn("secret-", json.dumps(report))
            path.chmod(0o644)
            with self.assertRaisesRegex(bench.BenchError, "private regular file"):
                bench.setup_command(path)


if __name__ == "__main__":
    unittest.main(verbosity=2)
