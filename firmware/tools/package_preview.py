#!/usr/bin/env python3
"""Package generic ESP-IDF output and pinned dependency notices, without private NVS."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import zipfile

# No wildcard binary copying: a private NVS image can never enter this allowlist.
BUILD_FILES = (
    'bootloader/bootloader.bin', 'partition_table/partition-table.bin',
    'ota_data_initial.bin', 'cabin_monitor.bin', 'flash_args', 'flasher_args.json',
)
# Exact notice set retained in the initial local preview. Paths are relative to
# pinned ESP-IDF v5.5.2, including its recursive submodules. Missing files fail
# packaging, so a changed SDK cannot silently drop a dependency notice.
SDK_NOTICES = (
    'LICENSE',
    'components/bt/common/tinycrypt/LICENSE',
    'components/bt/controller/lib_esp32/LICENSE',
    'components/bt/controller/lib_esp32c2/esp32c2-bt-lib/NOTICE',
    'components/bt/controller/lib_esp32c3_family/LICENSE',
    'components/bt/controller/lib_esp32c5/esp32c5-bt-lib/NOTICE',
    'components/bt/controller/lib_esp32c6/esp32c6-bt-lib/NOTICE',
    'components/bt/controller/lib_esp32h2/esp32h2-bt-lib/NOTICE',
    'components/bt/esp_ble_mesh/lib/lib/LICENSE',
    'components/bt/host/nimble/nimble/LICENSE',
    'components/bt/host/nimble/nimble/NOTICE',
    'components/bt/host/nimble/nimble/ext/tinycrypt/LICENSE',
    'components/freertos/FreeRTOS-Kernel/LICENSE.md',
    'components/lwip/lwip/COPYING',
    'components/lwip/lwip/contrib/apps/LwipMibCompiler/SharpSnmpLib/license.txt',
    'components/json/cJSON/LICENSE',
    'components/json/cJSON/tests/unity/docs/license.txt',
    'components/mbedtls/mbedtls/LICENSE',
    'components/mbedtls/mbedtls/framework/LICENSE',
    'components/esp_wifi/lib/LICENSE',
    'components/esp_phy/lib/LICENSE',
    'components/esp_coex/lib/LICENSE',
    'components/newlib/COPYING.NEWLIB',
    'components/newlib/COPYING.picolibc',
    'components/bootloader/subproject/components/micro-ecc/micro-ecc/LICENSE.txt',
)


def package(build: Path, sdk: Path, output: Path) -> Path:
    firmware = Path(__file__).resolve().parents[1]
    project = firmware.parent
    build, sdk, output = build.resolve(), sdk.resolve(), output.resolve()
    if output.exists() and any(output.iterdir()):
        raise ValueError('Output must be absent or empty; refusing to include stale/private files.')
    version, expected_commit = (firmware / 'SDK_VERSION').read_text().splitlines()
    actual_commit = subprocess.check_output(
        ['git', '-C', str(sdk), 'rev-parse', 'HEAD'], text=True).strip()
    if actual_commit != expected_commit:
        raise ValueError('SDK commit differs from firmware/SDK_VERSION')
    sources = {name: build / name for name in BUILD_FILES}
    sources.update({
        'FLASHING.md': firmware / 'README.md',
        'SDK_VERSION': firmware / 'SDK_VERSION',
        'licenses/Cabin-Monitor-MIT.txt': project / 'LICENSE',
        'licenses/THIRD_PARTY_NOTICES.md': project / 'THIRD_PARTY_NOTICES.md',
        'licenses/Waveshare-Apache-2.0.txt': firmware / 'licenses/Waveshare-Apache-2.0.txt',
        'licenses/Waveshare-Adaptation-NOTICE.txt': firmware / 'components/cabin_board/NOTICE',
        'licenses/Nayuki-QR-MIT.txt': firmware / 'licenses/Nayuki-QR-MIT.txt',
        'licenses/Nayuki-QR-NOTICE.txt': firmware / 'components/cabin_setup_qr/NOTICE',
    })
    sources.update({'licenses/esp-idf/' + name: sdk / name for name in SDK_NOTICES})
    for name, source in sources.items():
        if not source.is_file():
            raise ValueError(f'Required artifact or notice is missing: {name}')
    # Check generated flashing instructions too: no hidden NVS/other binary entry.
    flash = json.loads((build / 'flasher_args.json').read_text())
    expected_flash = {
        '0x0': 'bootloader/bootloader.bin',
        '0x8000': 'partition_table/partition-table.bin',
        '0xf000': 'ota_data_initial.bin',
        '0x20000': 'cabin_monitor.bin',
    }
    if flash.get('flash_files') != expected_flash:
        raise ValueError('Unexpected flash file/offset mapping; refusing preview package.')
    # flash_args is the command users run, so verify its positional mappings too.
    import shlex
    tokens = shlex.split((build / 'flash_args').read_text())
    actual_flash = {}
    for i, token in enumerate(tokens):
        if token.startswith('0x'):
            if i + 1 >= len(tokens):
                raise ValueError('Truncated flash_args')
            actual_flash[token] = tokens[i + 1]
    if actual_flash != expected_flash:
        raise ValueError('Unexpected flash_args mapping; refusing preview package.')
    output.mkdir(parents=True, exist_ok=True)
    for name, source in sources.items():
        target = output / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    hashes = {
        name: {'bytes': (output / name).stat().st_size,
               'sha256': hashlib.sha256((output / name).read_bytes()).hexdigest()}
        for name in BUILD_FILES
    }
    evidence = {
        'status': 'build_artifacts_packaged_not_hardware_tested',
        'sdk_version': version, 'sdk_commit': actual_commit,
        'private_nvs_included': False, 'sdk_notice_files': len(SDK_NOTICES),
        'files': hashes,
        'validation': 'Packaging does not run firmware or tests. See CI and docs/evidence/firmware-build.json.',
    }
    (output / 'build-evidence.json').write_text(json.dumps(evidence, indent=2) + '\n')
    (output / 'SHA256SUMS').write_text(''.join(
        f'{item["sha256"]}  {name}\n' for name, item in hashes.items()))
    version = json.loads((build / 'project_description.json').read_text())['project_version']
    import re
    if not re.fullmatch(r'[A-Za-z0-9._-]{1,31}', version):
        raise ValueError('Unexpected project version')
    archive = output / f'cabin-monitor-{version}.zip'
    # Fixed metadata/order makes packaging reproducible for identical inputs.
    members = sorted([*sources, 'build-evidence.json', 'SHA256SUMS'])
    with zipfile.ZipFile(archive, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name in members:
            info = zipfile.ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            z.writestr(info, (output / name).read_bytes())
    return archive


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', '--builddir', type=Path, required=True)
    parser.add_argument('--sdk-root', '--sdkroot', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True,
                        help='Dedicated absent or empty directory for the upload artifact')
    args = parser.parse_args()
    try:
        archive = package(args.build_dir, args.sdk_root, args.output)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
    print(f'Generic preview: {archive}')
    print(f'Retained {len(SDK_NOTICES)} SDK notices plus six project/vendor notices; no private NVS.')


if __name__ == '__main__':
    main()
