"""Target-specific Windows RAM entry for the Nano 4G read-only monitor.

Uses the published freemyipod certificate container and the installed Apple
Windows driver. This only launches a bounded Linnet SRAM payload. It cannot
install, program or erase NAND. See the target's boot-route research notes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import time
import zlib

from tools.link.apple_dfu import AppleDFU, interfaces
from tools.link.nano4_monitor import PID, ENTRY, _artifacts, _boot_artifacts, _output, connect, hello, upload
from tools.studio.targets import ROOT
from tools.inspect.windows_runtime import powershell_executable

CONTAINER_SHA256 = '9234988374786719ad363624d17cc60d5ea1ecd75a97d99aa75dc0a180a72d7f'

def _read(path, size, digest):
    path = Path(path)
    if path.is_symlink() or not path.is_file() or path.stat().st_size != size:
        raise ValueError('Unexpected boot research input size or type')
    with path.open('rb') as stream:
        data = stream.read(size + 1)
    if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
        raise ValueError('Boot research input hash differs')
    return data


def _query(script):
    result = subprocess.run([powershell_executable(), '-NoProfile', '-NonInteractive', '-Command',
                             "$ErrorActionPreference='Stop'; " + script],
                            capture_output=True, text=True, encoding='utf-8', timeout=30,
                            creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode:
        raise RuntimeError('Windows USB observation failed')
    return json.loads(result.stdout.lstrip('\ufeff') or 'null')


def _location(path):
    parts = path.split('#')
    # Apple can append mux interface components after the device-interface GUID.
    # The USB instance still consists of the first hardware and instance fields.
    if len(parts) < 4 or not re.fullmatch(r'vid_05ac&pid_1225', parts[1], re.I):
        raise ValueError('Expected an enumerated Nano 4G DFU interface')
    instance = 'USB\\' + parts[1] + '\\' + parts[2]
    quoted = "'" + instance.replace("'", "''") + "'"
    locations = _query('ConvertTo-Json -Compress -InputObject @((Get-PnpDeviceProperty '
        '-InstanceId ' + quoted + ' -KeyName DEVPKEY_Device_LocationPaths).Data)')
    if not isinstance(locations, list) or not locations or not all(isinstance(x, str) and x for x in locations):
        raise RuntimeError('Physical USB location unavailable')
    return sorted(x.upper() for x in locations)


def launch(directory, container, receipt):
    report, code = _artifacts(directory)
    image = bytearray(_read(container, 131072, CONTAINER_SHA256))
    if any(image[0x50:0x1fd40]) or image[0x1fffa:0x1fffe] != b'RDDA':
        raise ValueError('Unexpected Nano certificate container layout')
    image[0x50:0x50 + len(code)] = code
    struct.pack_into('<I', image, 0x1fffa, ENTRY)
    expected, _ = _boot_artifacts(directory)
    return _launch_image(report, image, receipt, expected=expected)


def _candidate_image(directory, image_directory):
    report, code = _artifacts(directory)
    expected, _ = _boot_artifacts(directory)
    image_directory = Path(image_directory)
    manifest = image_directory / 'image.json'
    if manifest.is_symlink() or not 1 <= manifest.stat().st_size <= 65536:
        raise ValueError('Invalid read-only candidate manifest')
    candidate = json.loads(manifest.read_text(encoding='utf-8'))
    source = ROOT / 'targets/nano4g-n58s/bootstrap/image_entry.S'
    if (candidate.get('format') != 'linnet-n58-readonly-image-candidate-v1' or
            candidate.get('target_id') != 'nano4g-n58s' or
            candidate.get('monitor_build_id') != report['build_id'] or
            candidate.get('boot_monitor_build_id', report['build_id']) != expected['build_id'] or
            candidate.get('boot_entry_address', report['entry_address']) != expected['entry_address'] or
            candidate.get('persistent_write_commands') is not False or
            candidate.get('installation_authorized') is not False or
            candidate.get('source_sha256') != hashlib.sha256(source.read_bytes()).hexdigest() or
            candidate.get('bytes') != 0x600 + 0x1c000 + 128 + 702 or
            type(candidate.get('entry_bytes')) is not int or
            not 32 <= candidate['entry_bytes'] <= 1024):
        raise ValueError('Unexpected read-only candidate identity or bounds')
    image = _read(image_directory / 'monitor.img1', candidate['bytes'], candidate['sha256'])
    offset = 0xc00 + candidate['entry_bytes']
    if (image[:8] != b'87202.0\x04' or
            struct.unpack_from('<5I', image, 8) != (0x600, 0x1c000, 0x1c33e, 0x1c080, 702) or
            image[0x600:0xc00] != bytes.fromhex('0000a0e1') * 384 or
            image[offset:offset + len(code)] != code or
            hashlib.sha256(image[:64]).hexdigest() !=
            'af7f2dcb547bc2b23021023c706a2b092cd5736e34bf7f867fe323fb2af98f65'):
        raise ValueError('Read-only candidate payload differs')
    return report, candidate, image


def launch_candidate(directory, image_directory, receipt):
    """Launch only the prepared read-only image, through stock DFU in RAM."""
    report, _, image = _candidate_image(directory, image_directory)
    expected, _ = _boot_artifacts(directory)
    if expected.get('guarded_recovery_runtime') is True:
        raise ValueError('Use the explicit guarded-shell acceptance observer for this non-USB recovery loader')
    return _launch_image(report, image, receipt, expected=expected)


def exercise_guarded_shell(directory,image_directory,receipt):
    """RAM-only refusal acceptance. No Root publication or NAND write grant.

    A missing/invalid recovery namespace must reconnect the retained SRAM shell,
    not the non-USB loader and not Apple. Successful R entry needs a separate
    native recovery observer after a separately admitted namespace exists.
    """
    report,candidate,image=_candidate_image(directory,image_directory)
    if (report.get('guarded_recovery_source') is not True or
            report.get('unconditional_Apple_fallback') is not False or
            candidate.get('guarded_recovery_source') is not True):
        raise ValueError('Expected the explicitly guarded recovery source')
    result=_launch_image(report,image,receipt,expected=report,wait_seconds=180)
    from tools.link.nano4_monitor import connect
    device,_=connect(report['build_id'])
    with device:
        raw=device.control(0xc0,0x7b,length=64)
    if raw[:8]!=b'LNN4AUT1':raise RuntimeError('Missing guarded source outcome')
    values=struct.unpack_from('<6I',raw,8)
    if not 0x100<=values[0]<=0x106:
        raise RuntimeError('Guarded source did not report a recovery refusal')
    result.update(phase='guarded-recovery-refusal-SRAM-shell-verified',guarded_refusal=values[0]-0x100,
        autoboot=list(values),runtime_build_id=raw[32:64].hex(),namespace_or_R_entry_qualified=False)
    destination=_output(receipt)
    import os
    with destination.open('w',encoding='utf-8') as stream:
        stream.write(json.dumps(result,indent=2)+'\n');stream.flush();os.fsync(stream.fileno())
    return result


def exercise_nand_layout(directory, image_directory, receipt, *, running_directory=None):
    """Exercise the NAND body address in SRAM; autoboot may read NAND media."""
    report, candidate, image = _candidate_image(directory, image_directory)
    expected, _ = _boot_artifacts(directory)
    from tools.link.nano4_monitor import _runtime_artifacts, _hardware_idle
    current = _runtime_artifacts(running_directory)[0] if running_directory is not None else expected
    payload = image[0x600:0xc00 + candidate['entry_bytes'] + report['bytes']]
    destination = _output(receipt)
    result = dict(format='linnet-n58-ram-layout-entry-v1', phase='selected',
                  build_id=expected['build_id'], loader_build_id=report['build_id'],
                  image_sha256=hashlib.sha256(image).hexdigest(),
                  persistent_writes=False,
                  nand_access='automatic-readonly-volume' in expected.get('capabilities', []),
                  nand_layout_entry_verified=False, standalone_boot_verified=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    try:
        device, _ = connect(current['build_id'])
        with device:
            _hardware_idle(device, current)
            upload(device, payload)
            before = hello(device, current['build_id'])
            crc = zlib.crc32(payload)
            device.control(0x40, 0x5f, value=crc & 0xffff, index=crc >> 16)
        deadline = time.monotonic() + 25
        while time.monotonic() < deadline:
            try:
                device, identity = connect(expected['build_id'])
                with device:
                    execution = _verify_execution(device, expected)
            except (OSError, RuntimeError):
                time.sleep(.2)
                continue
            # A fresh monitor has reset its counters. A reply before the
            # asynchronous handoff completes cannot establish execution.
            if current['build_id'] != expected['build_id'] or identity['requests'] < before['requests']:
                result.update(phase='ram-layout-entry-verified', identity=identity,
                              nand_layout_entry_verified=True, execution=execution)
                return result
            time.sleep(.2)
        raise TimeoutError('NAND-layout RAM entry did not complete a fresh handshake')
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')


def _verify_execution(device, report):
    if report['format'] == 'linnet-n58-sdram-monitor-v1':
        from tools.link.nano4_memory import verify_runtime_execution
        return verify_runtime_execution(device, report)
    return None


def observe_image(report, location, *, wait_seconds=25):
    """Observe one exact RAM monitor at its saved USB port; never upload/reset."""
    deadline = time.monotonic() + wait_seconds
    while time.monotonic() < deadline:
        candidates = []
        for row in interfaces(pids=(PID,)):
            try:
                if _location(row['path']) == location:
                    candidates.append(row)
            except (OSError, RuntimeError, ValueError):
                continue
        if len(candidates) > 1:
            raise RuntimeError('More than one Nano interface matches the saved physical USB port')
        if candidates:
            try:
                device = AppleDFU(candidates[0]['path'], pids=(PID,))
            except ValueError as error:
                if str(error) != 'Select a currently enumerated Apple DFU interface':
                    raise
                # Windows can replace the interface between enumeration and
                # open. Retry only discovery, never the accepted RAM transfer.
                time.sleep(.1)
                continue
            except (OSError, RuntimeError):
                time.sleep(.1)
                continue
            try:
                with device:
                    identity = hello(device, report['build_id'])
                    execution = _verify_execution(device, report)
            except (OSError, RuntimeError):
                time.sleep(.1)
                continue
            return dict(identity=identity, execution=execution, code_execution_verified=True)
        time.sleep(.1)
    raise TimeoutError('Nano monitor did not complete its handshake; the RAM transfer has not been repeated')


def _launch_image(report, image, receipt, *, expected=None,wait_seconds=25):
    expected = expected or report
    rows = interfaces(pids=(PID,))
    if len(rows) != 1:
        raise RuntimeError('Connect exactly one Nano 4G in BootROM DFU')
    location = _location(rows[0]['path'])
    destination = _output(receipt)
    result = dict(format='linnet-n58-monitor-launch-v1', phase='selected',
                  build_id=expected['build_id'], loader_build_id=report['build_id'],
                  image_sha256=hashlib.sha256(image).hexdigest(),
                  persistent_writes=False, blocks_sent=0, code_execution_verified=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    try:
        wire = bytes(image) + struct.pack('<I', zlib.crc32(image) ^ 0xffffffff)
        with AppleDFU(rows[0]['path'], pids=(PID,)) as device:
            descriptor = device.control(0x80, 6, value=0x100, length=18)
            if descriptor[8:12] != bytes.fromhex('ac052512') or descriptor[16] == 0:
                raise RuntimeError('Expected the original BootROM DFU descriptor')
            if device.state() != 2:
                raise RuntimeError('Expected idle BootROM DFU')
            result['phase'] = 'uploading-ram'; save()
            for block, offset in enumerate(range(0, len(wire), 2048)):
                device.control(0x21, 1, value=block, data=wire[offset:offset + 2048])
                device.wait_state({5})
                result['blocks_sent'] = block + 1
            result['phase'] = 'manifesting-ram'; save()
            device.control(0x21, 1, value=result['blocks_sent'])
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                try:
                    state, _ = device.status()
                except OSError as error:
                    result['manifest_transport_end'] = type(error).__name__
                    break
                if state == 2:
                    raise RuntimeError('BootROM rejected the monitor')
                time.sleep(.1)
        result['phase'] = 'verifying-monitor'; save()
        observed = observe_image(expected, location, wait_seconds=wait_seconds)
        result.update(phase='monitor-handshake-verified', **observed)
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--container', type=Path)
    mode.add_argument('--candidate-directory', type=Path)
    parser.add_argument('--exercise-nand-layout', action='store_true',
                        help='Use the running monitor to exercise the NAND address layout in RAM')
    parser.add_argument('--running-directory', type=Path,
                        help='Current diagnostic runtime when different from the candidate bundle')
    parser.add_argument('--receipt', type=Path, required=True)
    args = parser.parse_args()
    if args.exercise_nand_layout:
        if not args.candidate_directory:
            parser.error('--exercise-nand-layout requires --candidate-directory')
        result = exercise_nand_layout(args.directory, args.candidate_directory, args.receipt,
                                      running_directory=args.running_directory)
    elif args.candidate_directory:
        result = launch_candidate(args.directory, args.candidate_directory, args.receipt)
    else:
        result = launch(args.directory, args.container, args.receipt)
    print(json.dumps(result, indent=2))
