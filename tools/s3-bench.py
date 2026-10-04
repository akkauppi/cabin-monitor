#!/usr/bin/env python3
"""Bounded USB client with explicit private-file setup; no automatic registration or flashing."""
from __future__ import annotations

import argparse
from collections import deque
from datetime import datetime, timezone
import json
import math
import os
from pathlib import Path
import re
import stat
import sys
import tempfile
import time

MAX_LINE = 8192
MAX_SAMPLES = 1000
SENSOR_ID = re.compile(r"[0-9A-F]{12}\Z")
KINDS = {"status", "candidates", "readings", "ok", "error"}
SENSOR_FIELDS = {
    "sensor_id", "name", "temperature_c", "humidity_pct", "pressure_pa",
    "battery_mv", "tx_power_dbm", "rssi_dbm", "last_packet_age_ms",
    "last_measurement_age_ms", "packet_count", "measurement_count", "rssi_min",
    "rssi_max", "quality_flags", "stale", "local_warning",
}
STATUS_FIELDS = {
    "boot_id", "uptime_ms", "mode", "registered_count", "queue_depth",
    "clock_quality", "firmware_version", "storage_error", "loss_count",
    "quarantine_depth", "discovery_active", "discovery_remaining_seconds",
    "wifi_connected", "backend_state", "free_heap", "minimum_free_heap",
    "reset_reason", "setup_active", "cloud_enabled", "cloud_enrolled", "backend_status",
    "queue_capacity", "volatile_records", "data_loss_count", "quarantined_records",
    "storage_ready", "storage_status", "packet_queue_loss", "free_heap_bytes",
    "free_psram_bytes", "battery_mv",
    "free_internal_heap_bytes", "minimum_free_internal_heap_bytes",
    "largest_internal_block_bytes", "acquisition_stack_free_bytes",
    "display_stack_free_bytes", "upload_stack_free_bytes",
    "maintenance_stack_free_bytes", "usb_stack_free_bytes",
    "setup_remaining_seconds", "ble_scanning", "setup_join_count",
    "setup_disconnect_reason", "setup_ip_lease_count",
    "elf_sha256", "ota_request_id", "ota_status", "ota_detail", "display_ready",
}


class BenchError(Exception):
    """A command failed or the device did not supply usable evidence."""


def utc_now():
    return datetime.now(timezone.utc).isoformat(timespec="milliseconds")


def bounded_int(minimum, maximum):
    def parse(value):
        try:
            number = int(value)
        except ValueError as error:
            raise argparse.ArgumentTypeError("must be an integer") from error
        if not minimum <= number <= maximum:
            raise argparse.ArgumentTypeError(f"must be {minimum}–{maximum}")
        return number
    return parse


def registration(value):
    sensor_id, separator, name = value.partition(":")
    sensor_id = sensor_id.upper()
    if not separator or not SENSOR_ID.fullmatch(sensor_id):
        raise argparse.ArgumentTypeError("use 12-digit sensor ID:Name, without MAC colons")
    if not 1 <= len(name) <= 24 or any(not (32 <= ord(char) <= 126 or char in "ÄÖÅäöå") for char in name):
        raise argparse.ArgumentTypeError("name must be 1–24 printable characters, including ÄÖÅäöå")
    if name != name.strip():
        raise argparse.ArgumentTypeError("name cannot begin or end with spaces")
    return sensor_id, name


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--list", action="store_true", help="list local serial-port metadata and exit")
    parser.add_argument("--port", help="explicit serial device; never selected automatically")
    parser.add_argument("--scan", type=bounded_int(1, 300), metavar="SECONDS",
                        help="temporarily discover RAWv2 candidates; does not register them")
    parser.add_argument("--local", action="store_true",
                        help="explicitly enable local mode on an unconfigured/local gateway")
    parser.add_argument("--setup", type=Path, metavar="PRIVATE_JSON",
                        help="save Wi-Fi/cloud setup from a private JSON file and restart; credentials are not reported")
    parser.add_argument("--register", type=registration, action="append", default=[], metavar="ID:NAME",
                        help="explicitly register a recently discovered tag in local mode; repeat up to five")
    parser.add_argument("--monitor", type=bounded_int(1, 86400), metavar="SECONDS",
                        help="poll registered readings and health for a bounded duration")
    parser.add_argument("--expect-sensors", type=bounded_int(1, 16), metavar="COUNT",
                        help="exit 3 when fewer distinct tags supplied live evidence during this run")
    parser.add_argument("--output", type=Path, default=Path(".local/s3-report.json"),
                        help="private JSON report (default: .local/s3-report.json)")
    args = parser.parse_args(argv)
    if args.list:
        if args.port or args.scan or args.local or args.setup or args.register or args.monitor or args.expect_sensors:
            parser.error("--list is a separate read-only operation")
        return args
    if not args.port:
        parser.error("--port is required; use --list to identify the connected device")
    if args.setup and (args.scan or args.local or args.register or args.monitor or args.expect_sensors):
        parser.error("--setup restarts the bridge; run it separately from other operations")
    if len(args.register) > 5 or len({item[0] for item in args.register}) != len(args.register):
        parser.error("register at most five distinct sensor IDs")
    if args.expect_sensors and not (args.scan or args.monitor):
        parser.error("--expect-sensors requires --scan or --monitor")
    return args


def setup_command(path):
    """Read credentials from a private file, never from argv or the report."""
    try:
        with path.open("rb") as source:
            info = os.fstat(source.fileno())
            if not stat.S_ISREG(info.st_mode) or (os.name == "posix" and info.st_mode & 0o077):
                raise BenchError("Setup JSON must be a private regular file (chmod 600)")
            raw = source.read(8193)
        if len(raw) > 8192:
            raise BenchError("Setup JSON is too large")
        def unique_fields(pairs):
            result = {}
            for key, value in pairs:
                if key in result:
                    raise ValueError("duplicate field")
                result[key] = value
            return result
        values = json.loads(raw, object_pairs_hook=unique_fields, parse_constant=_invalid_constant)
        fields = {"mode", "ssid", "password", "endpoint", "enrollment"}
        if (not isinstance(values, dict) or set(values) != fields or
                any(not isinstance(value, str) for value in values.values()) or
                values["mode"] not in {"local", "cloud"}):
            raise ValueError("invalid fields")
        body = json.dumps(values, ensure_ascii=True, separators=(",", ":"))
        if len(body) > 2048:
            raise BenchError("Setup JSON exceeds the device's 2 KiB limit")
        return "SETUP " + body
    except (OSError, ValueError, UnicodeError, RecursionError) as error:
        # A JSON decoder's error may contain source text: never print it.
        raise BenchError("Cannot read valid setup JSON; check its five documented fields") from error


def _invalid_constant(value):
    raise ValueError(f"non-JSON constant {value}")


class LineDecoder:
    """Ignore ordinary firmware logs and bound memory for malformed serial input."""
    def __init__(self):
        self.pending = bytearray()
        self.discarding = False
        self.oversized_lines = 0
        self.invalid_messages = 0

    def feed(self, chunk):
        messages = []
        for byte in chunk:
            if byte == 10:
                if not self.discarding:
                    line = bytes(self.pending).rstrip(b"\r")
                    if line.startswith(b"CABIN "):
                        try:
                            message = json.loads(line[6:].decode("utf-8"), parse_constant=_invalid_constant)
                            if not isinstance(message, dict) or message.get("kind") not in KINDS:
                                raise ValueError("unsupported response")
                            messages.append(message)
                        except (ValueError, UnicodeError, RecursionError):
                            self.invalid_messages += 1
                self.pending.clear()
                self.discarding = False
            elif not self.discarding:
                if len(self.pending) >= MAX_LINE:
                    self.pending.clear()
                    self.discarding = True
                    self.oversized_lines += 1
                else:
                    self.pending.append(byte)
        return messages


def _scalar(value):
    if value is None or isinstance(value, bool):
        return value
    if isinstance(value, int) and abs(value) <= (1 << 64) - 1:
        return value
    if isinstance(value, float) and math.isfinite(value):
        return value
    if isinstance(value, str) and len(value) <= 128 and all(char.isprintable() for char in value):
        return value
    raise BenchError("Device returned a malformed diagnostic field")


def sanitize(message):
    """Only documented diagnostics enter a report; never copy arbitrary device logs."""
    kind = message["kind"]
    result = {"kind": kind}
    if kind in {"candidates", "readings"}:
        for key in ["boot_id", "uptime_ms", "discovering", "remaining_ms",
                    "overflow_packets", "packet_queue_loss"]:
            if key in message:
                result[key] = _scalar(message[key])
        sensors = message.get("sensors")
        if not isinstance(sensors, list) or len(sensors) > 16:
            raise BenchError("Device returned an invalid or oversized sensor list")
        result["sensors"] = []
        ids = set()
        for sensor in sensors:
            if not isinstance(sensor, dict):
                raise BenchError("Device returned a malformed sensor")
            sensor_id = sensor.get("sensor_id")
            if not isinstance(sensor_id, str) or not SENSOR_ID.fullmatch(sensor_id) or sensor_id in ids:
                raise BenchError("Device returned an invalid or duplicate sensor ID")
            ids.add(sensor_id)
            result["sensors"].append({key: _scalar(value) for key, value in sensor.items()
                                      if key in SENSOR_FIELDS})
    elif kind == "status":
        result.update({key: _scalar(value) for key, value in message.items() if key in STATUS_FIELDS})
    elif kind == "ok":
        for key in ["operation", "sensor_id"]:
            if key in message:
                result[key] = _scalar(message[key])
    else:
        for key in ["code", "operation", "message"]:
            if key in message:
                result[key] = _scalar(message[key])
    return result


class Report:
    def __init__(self, port, output, expect=None):
        self.output = output
        self.samples = deque(maxlen=MAX_SAMPLES)
        self.total_samples = 0
        self.seen = set()
        self.latest = {}
        self.data = {"schema_version": 1, "started_at": utc_now(), "finished_at": None,
                     "port": port, "result": "running", "expected_sensor_count": expect,
                     "evidence": "USB responses from the selected device; no visual or power test",
                     "commands": [], "errors": []}

    def observe(self, message):
        message = sanitize(message)
        sample = {"received_at": utc_now(), **message}
        self.samples.append(sample)
        self.total_samples += 1
        self.latest[message["kind"]] = sample
        for sensor in message.get("sensors", []):
            # Heard means an actual recently received packet, not merely a configured ID.
            age = sensor.get("last_packet_age_ms")
            packets = sensor.get("packet_count")
            packet_evidence = (isinstance(packets, (int, float)) and not isinstance(packets, bool)
                               and packets > 0)
            # READINGS supplies the actual reception age but need not carry a
            # lifetime counter. Unknown/unheard registrations use a null age.
            if message["kind"] == "readings" and "packet_count" not in sensor:
                packet_evidence = True
            if (isinstance(age, (int, float)) and not isinstance(age, bool) and 0 <= age < 300_000
                    and packet_evidence):
                self.seen.add(sensor["sensor_id"])

    def write(self, decoder=None):
        data = {**self.data, "updated_at": utc_now(), "heard_sensor_ids": sorted(self.seen),
                "heard_sensor_count": len(self.seen), "sample_count": self.total_samples,
                "omitted_older_samples": max(0, self.total_samples - MAX_SAMPLES),
                "latest": self.latest, "samples": list(self.samples)}
        if decoder:
            data["serial_diagnostics"] = {"oversized_lines": decoder.oversized_lines,
                                          "invalid_messages": decoder.invalid_messages}
        self.output.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        # Atomic replacement prevents half a JSON report after interruption. The
        # temporary file is mode 0600 even if replacing a previously public file.
        descriptor, temporary = tempfile.mkstemp(prefix=".s3-report-", dir=self.output.parent)
        try:
            with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
                json.dump(data, stream, indent=2, allow_nan=False)
                stream.write("\n")
                stream.flush()
                os.fsync(stream.fileno())
            os.replace(temporary, self.output)
        finally:
            if os.path.exists(temporary):
                os.unlink(temporary)


class Client:
    def __init__(self, serial_port, report, clock=time.monotonic):
        self.serial = serial_port
        self.report = report
        self.clock = clock
        self.decoder = LineDecoder()

    def command(self, command, kind, operation=None, timeout=5):
        private = command.startswith("SETUP ")
        if len(command) > (2054 if private else 128) or "\n" in command or "\r" in command:
            raise BenchError("Invalid local command")
        encoded = (command + "\n").encode("utf-8")
        self.report.data["commands"].append({"sent_at": utc_now(),
                                            "command": "SETUP [redacted]" if private else command})
        if self.serial.write(encoded) != len(encoded):
            raise BenchError("Incomplete serial write; command was not retried")
        self.serial.flush()
        deadline = self.clock() + timeout
        while self.clock() < deadline:
            chunk = self.serial.read(512)
            matched = None
            for message in self.decoder.feed(chunk):
                self.report.observe(message)
                if message["kind"] == "error":
                    raise BenchError(f"Device rejected {command.split()[0]}: "
                                     f"{message.get('code', message.get('operation', 'unknown'))} "
                                     f"{message.get('message', '')}")
                if message["kind"] == kind and (operation is None or message.get("operation") == operation):
                    matched = message
            if matched is not None:
                return matched
        raise BenchError(f"No CABIN {kind} response to {command.split()[0]} within {timeout} s; "
                         "check port, installed firmware and competing serial monitors")


def show_sensors(message):
    print(f"{message['kind']}: {len(message.get('sensors', []))} entries")
    for sensor in message.get("sensors", []):
        def value(key, suffix=""):
            item = sensor.get(key)
            return "unknown" if item is None else f"{item}{suffix}"
        print(f"  {sensor['sensor_id']}  {value('temperature_c', ' C')}  "
              f"{value('humidity_pct', ' %RH')}  RSSI {value('rssi_dbm', ' dBm')}  "
              f"packet age {value('last_packet_age_ms', ' ms')}  "
              f"measurement age {value('last_measurement_age_ms', ' ms')}")


def run_session(args, serial_port, clock=time.monotonic, sleep=time.sleep):
    report = Report(args.port, args.output, args.expect_sensors)
    client = Client(serial_port, report, clock)
    exit_code = 0

    def checkpoint():
        report.write(client.decoder)

    def poll_for(seconds, callback):
        deadline = clock() + seconds
        while True:
            callback()
            checkpoint()
            remaining = deadline - clock()
            if remaining <= 0:
                break
            sleep(min(10, remaining))

    try:
        status = client.command("STATUS", "status")
        print(f"Device mode: {status.get('mode', 'unknown')}; "
              f"registered: {status.get('registered_count', 'unknown')}; "
              f"queue: {status.get('queue_depth', 'unknown')}")
        if args.setup:
            client.command(setup_command(args.setup), "ok", "SETUP")
            print("Setup saved; bridge will restart. Reconnect and check STATUS to verify connectivity.")
        if args.local:
            client.command("LOCAL", "ok", "LOCAL")
            client.command("STATUS", "status")
        if args.scan:
            client.command(f"DISCOVER {args.scan}", "ok", "DISCOVER")
            poll_for(args.scan, lambda: show_sensors(client.command("CANDIDATES", "candidates")))
        for sensor_id, name in args.register:
            client.command(f"REGISTER {sensor_id} {name}", "ok", "REGISTER")
        if args.register:
            client.command("STATUS", "status")
        if args.monitor:
            def monitor():
                show_sensors(client.command("READINGS", "readings"))
                client.command("STATUS", "status")
            poll_for(args.monitor, monitor)
        expected = args.expect_sensors
        if expected is not None and len(report.seen) < expected:
            report.data["result"] = "insufficient_sensor_evidence"
            report.data["errors"].append(f"Expected at least {expected} recently heard tags; "
                                         f"observed {len(report.seen)}")
            exit_code = 3
        else:
            report.data["result"] = "commands_completed"
        # A completed command run is deliberately not labelled a hardware pass.
    except KeyboardInterrupt:
        report.data["result"] = "interrupted"
        exit_code = 130
    except (BenchError, OSError) as error:
        report.data["result"] = "error"
        report.data["errors"].append(str(error))
        print(str(error), file=sys.stderr)
        exit_code = 2
    finally:
        report.data["finished_at"] = utc_now()
        checkpoint()
    print(f"Private report: {args.output}; recently heard tags: {len(report.seen)}; "
          f"result: {report.data['result']}")
    return exit_code


def main(argv=None):
    args = parse_args(argv)
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        print("pyserial is required. Use the ESP-IDF Python environment or see docs/s3-bench.md.",
              file=sys.stderr)
        return 2
    if args.list:
        for item in list_ports.comports():
            print(f"{item.device}\t{item.description}\t{item.hwid}")
        return 0
    try:
        # Linux's CDC driver activates a port with DTR and RTS asserted. On
        # Espressif native USB Serial/JTAG, lowering DTR first while RTS stays
        # asserted resets the SoC (and can fail with EPROTO). Retain both for
        # that interface; ordinary USB-UART adapters keep the prior defaults.
        native_usb = sys.platform.startswith("linux") and any(
            item.vid == 0x303A and item.pid == 0x1001 and
            os.path.realpath(item.device) == os.path.realpath(args.port)
            for item in list_ports.comports())
        port = serial.Serial(port=None, baudrate=115200, timeout=0.2, write_timeout=2)
        port.dtr = native_usb
        port.rts = native_usb
        if os.name == "posix":
            port.exclusive = True
        port.port = args.port
        port.open()
        try:
            return run_session(args, port)
        finally:
            port.close()
    except (OSError, serial.SerialException) as error:
        print(f"Cannot use {args.port}: {error}. No device was selected automatically.", file=sys.stderr)
        report = Report(args.port, args.output, args.expect_sensors)
        report.data.update(result="connection_error", finished_at=utc_now(), errors=[str(error)])
        report.write()
        return 2


if __name__ == "__main__":
    sys.exit(main())
