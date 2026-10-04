#!/usr/bin/env python3
"""Create a PRIVATE NVS image interactively; never embed deployment credentials in firmware."""
import argparse
import csv
import getpass
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--output', type=Path, required=True, help='Private output path, outside this checkout')
args = parser.parse_args()
root = Path(__file__).resolve().parents[2]
output = args.output.resolve()
if output.is_relative_to(root):
    parser.error('Credential image must be outside the repository.')
if output.exists():
    parser.error('Output exists; choose a new filename (no overwrite).')
idf = os.environ.get('IDF_PATH')
if not idf:
    parser.error('Source ESP-IDF v5.5.2 export.sh first.')
ssid = input('Cabin Wi-Fi name: ').strip()
password = getpass.getpass('Wi-Fi password (hidden): ')
endpoint = input('Gateway HTTPS URL ending /v1/ingest: ').strip()
url = urlsplit(endpoint)
if url.scheme != 'https' or not url.hostname or url.path != '/v1/ingest' or url.username or url.password or url.query or url.fragment:
    parser.error('Expected https://your-gateway-host/v1/ingest without query or credentials.')
gateway_id = input('Registered gateway ID: ').strip()
token = getpass.getpass('Gateway token (hidden; issued by owner setup tool): ')
if not re.fullmatch(r'[A-Za-z0-9_-]{1,64}', gateway_id) or not re.fullmatch(r'[A-Za-z0-9_-]{32,128}', token):
    parser.error('Invalid gateway ID/token format.')
if not 1 <= len(ssid.encode()) <= 32 or len(password.encode()) > 64 or len(endpoint) > 256:
    parser.error('SSID/password/endpoint too long.')
interval = input('Cloud window/upload seconds, 60 or 300 [300]: ').strip() or '300'
if interval not in ('60', '300'):
    parser.error('Only explicit 60- or 300-second profiles are supported.')
sensors = []
print('Explicit sensor registration: IDs must also be registered in the cloud. Blank ID finishes.')
for index in range(5):
    sensor_id = input(f'Sensor {index + 1} MAC (12 hex digits): ').strip().replace(':', '').upper()
    if not sensor_id:
        break
    if not re.fullmatch(r'[0-9A-F]{12}', sensor_id) or sensor_id == 'FFFFFFFFFFFF' or any(s['id'] == sensor_id for s in sensors):
        parser.error('Invalid, unavailable or duplicate MAC.')
    name = input('Display name (1-24 ASCII characters): ').strip()
    if not name.isascii() or not name.isprintable() or not 1 <= len(name) <= 24:
        parser.error('Current font supports printable ASCII names, 1-24 characters.')
    sensors.append({'id': sensor_id, 'name': name})
if not sensors:
    parser.error('Register at least one sensor explicitly.')
config = {'ssid': ssid, 'password': password, 'endpoint': endpoint, 'gateway_id': gateway_id, 'token': token, 'sensors': sensors, 'interval_seconds': int(interval)}
encoded = json.dumps(config, separators=(',', ':'), ensure_ascii=True)
if len(encoded) >= 2048:
    parser.error('Configuration exceeds the bounded NVS reader.')
os.umask(0o077)
output.parent.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix='cabin-private-') as directory:
    source = Path(directory) / 'config.csv'
    with source.open('w', newline='') as f:
        writer = csv.writer(f)
        writer.writerow(['key', 'type', 'encoding', 'value'])
        writer.writerow(['cabin', 'namespace', '', ''])
        writer.writerow(['json', 'data', 'string', encoded])
    tool = Path(idf) / 'components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py'
    subprocess.run([sys.executable, str(tool), 'generate', str(source), str(output), '0x6000'], check=True, stdout=subprocess.DEVNULL)
output.chmod(0o600)
print('Private NVS image created. Keep it out of Git, backups of public artifacts, and shared screenshots.')
print('Flash it only during initial technical setup; writing NVS replaces previous configuration.')
print('Use: python -m esptool --chip esp32s3 --port PORT write_flash 0x9000 PRIVATE_IMAGE')
