#!/usr/bin/env python3
"""Verify a signed ESP32-S3 build and stage up to three authenticated OTA assets.

Run with the pinned ESP-IDF Python environment (which provides espsecure).
This never deploys, updates a device, or packages the private signing key.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys


def prepare(build, key, root):
    config=json.loads((build/'config/sdkconfig.json').read_text())
    for flag in ('BOOTLOADER_APP_ROLLBACK_ENABLE','SECURE_SIGNED_APPS_NO_SECURE_BOOT',
                 'SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT','ESP_TASK_WDT_PANIC'):
        if config.get(flag) is not True:
            raise ValueError('Required firmware protection missing: '+flag)
    if config.get('SECURE_BOOT') or config.get('BOOTLOADER_APP_ANTI_ROLLBACK'):
        raise ValueError('This release workflow must not enable hardware security eFuses')
    binary=build/'cabin_monitor.bin'
    data=binary.read_bytes()
    if not 4096<len(data)<=0x300000 or data[0]!=0xe9 or struct.unpack_from('<H',data,12)[0]!=9:
        raise ValueError('Not an ESP32-S3 image that fits an OTA slot')
    if struct.unpack_from('<I',data,32)[0]!=0xabcd5432:
        raise ValueError('Missing app descriptor')
    version=data[48:80].split(b'\0')[0].decode('ascii')
    project=data[80:112].split(b'\0')[0].decode('ascii')
    if project!='cabin_monitor' or not re.fullmatch(r'[A-Za-z0-9._-]{1,31}',version):
        raise ValueError('Unexpected image identity')
    subprocess.run([sys.executable,'-m','espsecure','verify_signature','--version','2',
                    '--keyfile',str(key),str(binary)],check=True,stdout=subprocess.DEVNULL)
    release={'version':version,'sha256':hashlib.sha256(data).hexdigest(),
             'elf_sha256':data[176:208].hex(),'size':len(data),'board':'waveshare-esp32s3-rlcd-4.2'}
    assets=root/'.local/ota-assets/firmware'
    assets.mkdir(parents=True,exist_ok=True)
    catalog=root/'packages/backend/firmware-releases.json'
    old=json.loads(catalog.read_text())
    if any(r['version']==version and r['sha256']!=release['sha256'] for r in old):
        raise ValueError('Published versions are immutable; increment the version before rebuilding')
    current=([release]+[r for r in old if r['sha256']!=release['sha256']])[:3]
    shutil.copyfile(binary,assets/(release['sha256']+'.bin'))
    # Fail closed if an older advertised release asset was lost.
    for r in current:
        image=(assets/(r['sha256']+'.bin')).read_bytes()
        if len(image)!=r['size'] or hashlib.sha256(image).hexdigest()!=r['sha256']:
            raise ValueError('Release asset does not match its catalog')
    catalog.write_text(json.dumps(current,indent=2)+'\n')
    keep={r['sha256']+'.bin' for r in current}
    for p in assets.glob('*.bin'):
        if p.name not in keep: p.unlink()
    return release


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build',type=Path,default=Path('firmware/build'))
    parser.add_argument('--key',type=Path,default=Path('.local/ota-signing-key.pem'))
    args=parser.parse_args()
    print(json.dumps(prepare(args.build.resolve(),args.key.resolve(),Path(__file__).resolve().parents[1]),indent=2))
