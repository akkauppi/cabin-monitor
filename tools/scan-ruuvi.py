#!/usr/bin/env python3
"""Bounded BlueZ RAWv2 discovery; no pairing, registration, uploads or radio reset.

Uses distribution python3-dbus/python3-gi. Run in a normal local terminal when
an agent sandbox cannot access the system D-Bus/Bluetooth adapter.
"""
import argparse
import json
import struct
import sys
import time
from pathlib import Path


def decode(data, rssi=None):
    data = bytes(data)
    if len(data) != 24 or data[0] != 5:
        return None
    temperature, humidity, pressure = struct.unpack('>hHH', data[1:7])
    power = int.from_bytes(data[13:15], 'big')
    sequence = int.from_bytes(data[16:18], 'big')
    battery, tx = power >> 5, power & 31
    return {
        'sensor_id': data[18:24].hex().upper(),
        'temperature_c': None if temperature == -32768 else temperature / 200,
        'humidity_pct': None if humidity == 65535 else humidity / 400,
        'pressure_pa': None if pressure == 65535 else pressure + 50000,
        'battery_mv': None if battery == 2047 else battery + 1600,
        'tx_power_dbm': None if tx == 31 else tx * 2 - 40,
        'sequence': None if sequence == 65535 else sequence,
        'rssi_dbm': rssi,
    }


def self_test():
    result = decode(bytes.fromhex('0512FC5394C37C0004FFFC040CAC364200CDCBB8334C884F'), -60)
    assert result['temperature_c'] == 24.3
    assert result['humidity_pct'] == 53.49
    assert result['pressure_pa'] == 100044
    assert result['battery_mv'] == 2977
    assert result['sensor_id'] == 'CBB8334C884F'
    assert decode(b'\x05') is None
    missing = decode(bytes.fromhex('05' + '80' + '00' + 'FF' * 21))
    assert missing['temperature_c'] is None and missing['humidity_pct'] is None
    print('PASS host discovery decoder: official vector, missing fields, truncation')


def scan(seconds, output):
    try:
        import dbus
        from dbus.mainloop.glib import DBusGMainLoop
        from gi.repository import GLib
        DBusGMainLoop(set_as_default=True)
        bus = dbus.SystemBus()
        manager = dbus.Interface(bus.get_object('org.bluez', '/'), 'org.freedesktop.DBus.ObjectManager')
        objects = manager.GetManagedObjects()
    except Exception as error:
        raise SystemExit(f'Bluetooth system D-Bus unavailable: {error}\nRun this command in a normal local terminal, outside the agent sandbox.')
    adapters = [path for path, interfaces in objects.items() if 'org.bluez.Adapter1' in interfaces]
    if not adapters:
        raise SystemExit('No BlueZ Bluetooth adapter found.')
    adapter_path = adapters[0]
    if not objects[adapter_path]['org.bluez.Adapter1'].get('Powered', False):
        raise SystemExit('Bluetooth adapter is off. Enable Bluetooth in desktop settings, then retry.')
    adapter = dbus.Interface(bus.get_object('org.bluez', adapter_path), 'org.bluez.Adapter1')
    seen = {}
    cache = {str(path): dict(interfaces.get('org.bluez.Device1', {})) for path, interfaces in objects.items()}
    started = time.monotonic()
    loop = GLib.MainLoop()

    def inspect(path, changed, live):
        props = cache.setdefault(str(path), {})
        props.update(changed)
        # Do not mistake BlueZ's cached device inventory for a live advertisement.
        if not live or not ('ManufacturerData' in changed or 'RSSI' in changed):
            return
        if not str(path).startswith(str(adapter_path) + '/'):
            return
        manufacturer = props.get('ManufacturerData', {})
        if 0x0499 not in manufacturer:
            return
        result = decode(manufacturer[0x0499], int(props['RSSI']) if 'RSSI' in props else None)
        if result is None:
            return
        key = result['sensor_id']
        previous = seen.get(key)
        result.update({
            'first_seen_seconds': previous['first_seen_seconds'] if previous else round(time.monotonic() - started, 2),
            'last_seen_seconds': round(time.monotonic() - started, 2),
            'advertisement_events': (previous['advertisement_events'] if previous else 0) + 1,
            'measurement_changes': (previous['measurement_changes'] if previous else 0) + (1 if previous is None or previous['sequence'] != result['sequence'] else 0),
            'rssi_min_dbm': min(previous['rssi_min_dbm'], result['rssi_dbm']) if previous and result['rssi_dbm'] is not None and previous['rssi_min_dbm'] is not None else result['rssi_dbm'],
            'rssi_max_dbm': max(previous['rssi_max_dbm'], result['rssi_dbm']) if previous and result['rssi_dbm'] is not None and previous['rssi_max_dbm'] is not None else result['rssi_dbm'],
        })
        seen[key] = result
        if previous is None:
            print(f"Found {key}: {result['temperature_c']} °C, {result['humidity_pct']} % RH, RSSI {result['rssi_dbm']} dBm", flush=True)

    def changed(interface, props, invalidated, path=None):
        if interface == 'org.bluez.Device1':
            inspect(path, props, True)

    def added(path, interfaces):
        if 'org.bluez.Device1' in interfaces:
            inspect(path, interfaces['org.bluez.Device1'], True)

    signals = [bus.add_signal_receiver(changed, signal_name='PropertiesChanged', dbus_interface='org.freedesktop.DBus.Properties', path_keyword='path'),
               bus.add_signal_receiver(added, signal_name='InterfacesAdded', dbus_interface='org.freedesktop.DBus.ObjectManager')]
    adapter.SetDiscoveryFilter(dbus.Dictionary({'Transport': 'le', 'DuplicateData': dbus.Boolean(True)}, signature='sv'))
    active = False
    try:
        adapter.StartDiscovery()
        active = True
        print(f'Scanning {adapter_path} for live Ruuvi RAWv2 advertisements for {seconds} seconds…', flush=True)
        GLib.timeout_add_seconds(seconds, lambda: (loop.quit(), False)[1])
        loop.run()
    except KeyboardInterrupt:
        pass
    finally:
        if active:
            adapter.StopDiscovery()
        for signal in signals:
            signal.remove()
    report = {'scan_seconds': round(time.monotonic() - started, 2), 'adapter': str(adapter_path), 'sensors': sorted(seen.values(), key=lambda r: r['rssi_dbm'] if r['rssi_dbm'] is not None else -999, reverse=True), 'notes': ['Discovery only; nothing registered or uploaded.', 'RSSI is signal strength, not a reliable distance measurement.', 'BlueZ may merge/reduce events; event count is not a calibrated packet count.']}
    output.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    output.write_text(json.dumps(report, indent=2) + '\n')
    output.chmod(0o600)
    print(json.dumps(report, indent=2))
    print(f'Private report saved to {output}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--seconds', type=int, default=45)
    parser.add_argument('--output', type=Path, default=Path('.local/ruuvi-scan.json'))
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.self_test:
        self_test()
    elif not 5 <= args.seconds <= 120:
        parser.error('--seconds must be between 5 and 120')
    else:
        scan(args.seconds, args.output)
