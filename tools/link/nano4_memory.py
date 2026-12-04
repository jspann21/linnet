"""Load a separately linked Nano SDRAM runtime through the Windows RAM monitor.

Uses the existing Apple driver, staged SRAM transfer, native copy/readback,
independent SDRAM readback, CRC-checked handoff and build/challenge handshake.
No NAND commands or unit identifiers are part of this operation.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import time
import zlib

from tools.link.apple_dfu import interfaces
from tools.link.nano4_dfu import _location
from tools.link.nano4_monitor import (
    PID, _artifacts, _hardware_idle, _output, connect, execution_location, upload,
)


def runtime_code_readback(device, report):
    if (report.get('format') != 'linnet-n58-sdram-monitor-v1' or
            'read-resident-code' not in report.get('capabilities', [])):
        raise ValueError('Runtime has no resident-code readback')
    count = (report['bytes'] + 3) & ~3
    raw = b''.join(device.control(0xc0, 0x78, value=offset, length=min(64, count - offset))
                   for offset in range(0, count, 64))
    return raw[:report['bytes']]


def runtime_code_digest(device, report):
    return hashlib.sha256(runtime_code_readback(device, report)).hexdigest()


def verify_runtime_execution(device, report):
    if report.get('format') != 'linnet-n58-sdram-monitor-v1':
        raise ValueError('Expected a separately linked SDRAM runtime')
    execution = execution_location(device)
    execution['code_sha256'] = runtime_code_digest(device, report)
    if execution['code_sha256'] != report['sha256']:
        raise RuntimeError('Executing SDRAM runtime code readback changed')
    if not all(0x08000000 <= int(execution[field], 16) < 0x08010000
               for field in ('pc', 'response', 'setup')):
        raise RuntimeError('Runtime did not report SDRAM execution and USB buffers')
    if not 0x22020000 <= int(execution['sp'], 16) < 0x2202c000:
        raise RuntimeError('Runtime stack is outside its reserved SRAM region')
    if any(execution[key] for key in ('instruction_cache_enabled', 'data_cache_enabled', 'mmu_enabled')):
        raise RuntimeError('Unexpected caches/MMU state for native SDRAM bring-up')
    return execution


def _observe(report, location):
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        try:
            rows = interfaces(pids=(PID,))
            if len(rows) != 1 or _location(rows[0]['path']) != location:
                time.sleep(.2)
                continue
            device, identity = connect(report['build_id'])
            with device:
                execution = verify_runtime_execution(device, report)
            # Native code and both DWC USB buffers must actually reside in
            # the linked SDRAM window. The intentional SRAM stack stays apart.
            return identity, execution
        except (OSError, RuntimeError):
            time.sleep(.2)
    raise TimeoutError('SDRAM runtime did not complete its native execution handshake')


def launch(directory, runtime_directory, output):
    current, _ = _artifacts(directory)
    runtime, code = _artifacts(runtime_directory, sdram=True)
    if any(r.get('sdram_profile') != 'n58-32mib-apple-104' for r in (current, runtime)):
        raise ValueError('Native SDRAM entry requires the complete Nano mode 1 memory profile')
    if 'read-memory-pad-state' not in current.get('capabilities', []):
        raise ValueError('Native SDRAM entry requires observable Nano memory pad controls')
    if not {'verified-sdram-entry', 'verified-sdram-staging', 'read-sdram'} <= set(current.get('capabilities', [])):
        raise ValueError('The SRAM monitor cannot load a native SDRAM runtime')
    if 'execution-location' not in runtime.get('capabilities', []):
        raise ValueError('The runtime cannot report its execution location')
    payload = code + bytes((-len(code)) % 4)
    if len(payload) > 0xffb0:
        raise ValueError('SDRAM runtime exceeds the verified staging window')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new SDRAM launch receipt')
    result = dict(format='linnet-n58-sdram-launch-v1', phase='selected',
                  source_build_id=current['build_id'], build_id=runtime['build_id'],
                  sha256=runtime['sha256'], bytes=len(code), padded_bytes=len(payload),
                  entry_address=runtime['entry_address'], persistent_writes=False,
                  execution_attempted=False, execution_verified=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    try:
        rows = interfaces(pids=(PID,))
        if len(rows) != 1:
            raise RuntimeError('Expected one Nano SRAM monitor')
        location = _location(rows[0]['path'])
        device, identity = connect(current['build_id'])
        result['source_identity'] = identity
        with device:
            _hardware_idle(device, current)
            raw = device.control(0xc0, 0x75, value=0x4c4e, length=64, timeout_ms=10000)
            if (raw[:8] != b'LNN4MEM1' or struct.unpack_from('<I', raw, 8)[0] != 1 or
                    struct.unpack_from('<I', raw, 32)[0] != 1 or
                    struct.unpack_from('<I', raw, 40)[0] != 0x09101030 or
                    struct.unpack_from('<I', raw, 60)[0] != 0):
                raise RuntimeError('Native SDRAM initialization/geometry admission failed')
            result['memory_admitted'] = True
            pads = device.control(0xc0, 0x74, value=2, length=64)
            if (pads[:32] != pads[32:] or struct.unpack_from('<I', pads, 8)[0] & 3 != 1 or
                    struct.unpack_from('<I', pads, 16)[0] != 0):
                raise RuntimeError('Nano memory pad control admission failed')
            result['memory_pad_control'] = f'{struct.unpack_from("<I", pads, 8)[0]:08x}'
            result['memory_clock_control'] = f'{struct.unpack_from("<I", pads, 16)[0]:08x}'
            clocks = device.control(0xc0, 0x74, value=1, length=64)
            if struct.unpack_from('<I', clocks, 60)[0] & (1 << 17):
                raise RuntimeError('Nano SDRAM retention clock is gated')
            result['memory_retention_clock_enabled'] = True
            result['source_execution'] = execution_location(device)
            save()
            upload(device, payload)
            status, copied = struct.unpack('<II', device.control(0xc0, 0x79, length=8, timeout_ms=10000))
            if (status, copied) != (1, len(payload)):
                raise RuntimeError('Native SDRAM copy/readback failed')
            readback = b''.join(device.control(0xc0, 0x78, value=offset, length=min(64, len(payload) - offset))
                                for offset in range(0, len(payload), 64))
            if readback != payload:
                raise RuntimeError('Independent complete SDRAM readback differs from the runtime')
            result.update(phase='sdram-readback-verified', native_copy_verified=True,
                          independent_readback_sha256=hashlib.sha256(readback).hexdigest())
            save()
            crc = zlib.crc32(payload)
            result.update(phase='handoff-requested', execution_attempted=True)
            save()
            device.control(0x40, 0x7c, value=crc & 0xffff, index=crc >> 16)
        identity, execution = _observe(runtime, location)
        result.update(phase='native-sdram-execution-verified', identity=identity,
                      execution=execution, same_physical_port_verified=True, execution_verified=True)
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--runtime-directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(launch(args.directory, args.runtime_directory, args.output), indent=2))
