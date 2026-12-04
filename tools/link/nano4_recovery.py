"""Exercise verified Apple bootloader handoff from SRAM; no persistent writes."""
import argparse
import hashlib
import json
from pathlib import Path
import time
import zlib

from tools.link.nano4_dfu import _location, _query, _read
from tools.link.nano4_monitor import PID, _artifacts, _output, connect, upload
from tools.link.apple_dfu import interfaces


def _payload(payload_directory):
    payload_directory = Path(payload_directory)
    manifest = payload_directory / 'monitor.json'
    if manifest.is_symlink() or not 1 <= manifest.stat().st_size <= 65536:
        raise ValueError('Invalid Apple handoff manifest')
    report = json.loads(manifest.read_text(encoding='utf-8'))
    if (report.get('format') != 'linnet-n58-apple-handoff-v1' or
            report.get('target_id') != 'nano4g-n58s' or
            report.get('persistent_write_commands') is not False or
            report.get('entry_address') != 0x22026000 or
            type(report.get('bytes')) is not int or not 32 <= report['bytes'] <= 0x5000 or
            len(bytes.fromhex(report.get('build_id', ''))) != 32):
        raise ValueError('Invalid Apple handoff payload identity or bounds')
    code = _read(payload_directory / 'monitor.bin', report['bytes'], report['sha256'])
    return report, code


def _observe_apple(report, location, result, *, wait_seconds=120):
    if type(wait_seconds) is not int or not 1 <= wait_seconds <= 180:
        raise ValueError('Apple USB wait must be between one and 180 seconds')
    started = time.monotonic()
    deadline = started + wait_seconds
    result.update(apple_usb_wait_limit_seconds=wait_seconds,
                  apple_usb_observation_attempts=0)
    while time.monotonic() < deadline:
        time.sleep(.5)
        result['apple_usb_observation_attempts'] += 1
        try:
            device, identity = connect(report['build_id'])
        except (OSError, RuntimeError):
            pass
        else:
            with device:
                status = int.from_bytes(device.control(0xc0, 0x61, length=4), 'little')
            if status != 6:
                result['handoff_status'] = status
                result['identity'] = identity
                raise RuntimeError(f'Apple handoff returned to its diagnostic monitor: status {status}')
        observed = _query("ConvertTo-Json -Compress -InputObject @("
            "Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "
            "'USB\\VID_05AC&PID_1263\\*' } | ForEach-Object { "
            "[pscustomobject]@{Status=$_.Status;Locations=@((Get-PnpDeviceProperty "
            "-InstanceId $_.InstanceId -KeyName DEVPKEY_Device_LocationPaths).Data)} })")
        result['apple_usb_wait_seconds'] = round(time.monotonic() - started, 3)
        if any(row.get('Status') == 'OK' and
               sorted(n.upper() for n in row.get('Locations', [])) == location
               for row in observed):
            result.update(phase='apple-usb-detected', apple_usb_detected=True)
            return result
    raise TimeoutError(f'Apple USB was not observed within {wait_seconds} seconds after the RAM handoff')


def handoff(directory, payload_directory, receipt, *, prepare_only=False, jump_prepared=False,
            require_secondary=False):
    report, code = _payload(payload_directory)
    if report.get('automatic_apple_entry'):
        raise ValueError('Use the interactive handoff payload for prepare/jump operations')
    current = None
    if not jump_prepared:
        current, _ = _artifacts(directory)
    rows = interfaces(pids=(PID,))
    if len(rows) != 1:
        raise RuntimeError('Expected exactly one running Nano monitor')
    location = _location(rows[0]['path'])
    destination = _output(receipt)
    result = dict(format='linnet-n58-apple-handoff-observation-v1', phase='selected',
                  build_id=report['build_id'], payload_sha256=hashlib.sha256(code).hexdigest(),
                  persistent_writes=False, apple_usb_detected=False,
                  apple_interface_confirmed=False, standalone_boot_verified=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    try:
        if not jump_prepared:
            device, identity = connect(current['build_id'])
            result['previous_identity'] = identity
            with device:
                upload(device, code)
                crc = zlib.crc32(code)
                device.control(0x40, 0x60, value=crc & 0xffff, index=crc >> 16)
        deadline = time.monotonic() + 25
        while time.monotonic() < deadline:
            time.sleep(.5)
            try:
                device, identity = connect(report['build_id'])
            except (OSError, RuntimeError):
                continue
            else:
                with device:
                    status = int.from_bytes(device.control(0xc0, 0x61, length=4), 'little')
                    bank = int.from_bytes(device.control(0xc0, 0x6c, length=4), 'little')
                result['handoff_status'] = status
                result['selected_boot_bank'] = bank
                result['identity'] = identity
                if status != 6:
                    raise RuntimeError(f'Apple image preparation failed: status {status}')
                if require_secondary and not 1 <= bank < 4:
                    raise RuntimeError('Apple handoff did not select a secondary boot copy')
                result.update(phase='apple-image-prepared', image_hash_verified=True,
                              model_key_decryption_verified=True)
                break
        else:
            raise TimeoutError('Apple preparation monitor did not complete its handshake')
        if prepare_only:
            return result
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        device, _ = connect(report['build_id'])
        with device:
            device.control(0x40, 0x62, value=0x4c4e)
        return _observe_apple(report, location, result)
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path)
    parser.add_argument('--payload-directory', type=Path, required=True)
    parser.add_argument('--receipt', type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--prepare-only', action='store_true')
    mode.add_argument('--jump-prepared', action='store_true')
    parser.add_argument('--require-secondary', action='store_true')
    args = parser.parse_args()
    if not args.jump_prepared and args.directory is None:
        parser.error('--directory is required to load the preparation payload')
    print(json.dumps(handoff(args.directory, args.payload_directory, args.receipt,
                            prepare_only=args.prepare_only, jump_prepared=args.jump_prepared,
                            require_secondary=args.require_secondary), indent=2))
