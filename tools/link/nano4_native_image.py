"""Read and validate an OS slot through the Nano's native FAT32 reader.

This prepares RAM only. It cannot publish boot state, enter an image or write
NAND. The native image-execution gate remains closed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import time

from tools.inspect.image import inspect
from tools.link.nano4_memory import verify_runtime_execution
from tools.link.nano4_monitor import _runtime_artifacts, _output, _hardware_idle, connect


def _status(raw):
    if len(raw) != 64 or raw[:8] != b'LNN4LOS1':
        raise RuntimeError('Unexpected native OS-image response')
    phase, error, slot, size, transferred, validation = struct.unpack_from('<Ii4I', raw, 8)
    if phase > 6 or slot > 1 or size > 0x400000 or transferred > size:
        raise RuntimeError('Native OS-image response exceeds its reservation')
    return dict(phase=phase, error=error, slot=slot, bytes=size,
                transferred=transferred, validation=validation, build_id=raw[32:64].hex())


def prepare(directory, slot, output, *, wait_seconds=180):
    if type(slot) is not int or slot not in (0, 1):
        raise ValueError('Select OS slot zero or one')
    if type(wait_seconds) is not int or not 1 <= wait_seconds <= 600:
        raise ValueError('Image preparation wait must be between one and 600 seconds')
    report, _ = _runtime_artifacts(directory)
    if 'native-readonly-image-prepare' not in report.get('capabilities', []):
        raise ValueError('This runtime has no native OS-image reader')
    destination = _output(output)
    result = dict(format='linnet-n58-native-image-prepare-v1', phase='selected', slot=slot,
                  persistent_writes=False, execution_attempted=False,
                  durable_boot_state_verified=False, observations=[])
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    try:
        device, result['identity'] = connect(report['build_id'])
        with device:
            _hardware_idle(device, report)
            current = _status(device.control(0xc0, 0x8a, value=slot + 1, index=0x4c4e, length=64))
            started = time.monotonic()
            previous = None
            while time.monotonic() - started < wait_seconds:
                marker = (current['phase'], current['transferred'])
                if marker != previous:
                    result['observations'].append(current)
                    previous = marker
                    save()
                if current['phase'] == 6:
                    result.update(phase='image-not-found' if current['error'] == -5 else 'image-rejected',
                                  native=current, execution=verify_runtime_execution(device, report))
                    return result
                if current['phase'] == 5:
                    if current['validation'] or current['transferred'] != current['bytes']:
                        raise RuntimeError('Native reader did not validate a complete image')
                    image = bytearray()
                    for offset in range(0, current['bytes'], 64):
                        address = report['image_stage_address'] - 0x08000000 + offset
                        count = min(64, current['bytes'] - offset)
                        raw = device.control(0xc0, 0x78, value=address & 0xffff,
                                             index=address >> 16, length=(count + 3) & ~3)
                        image.extend(raw[:count])
                    identity = inspect(image)
                    if identity['target_id'] != 'nano4g-n58s' or identity['build_id'] != current['build_id']:
                        raise RuntimeError('Independent image identity differs from native validation')
                    result.update(phase='image-prepared-and-readback-verified', native=current,
                                  image=identity, image_sha256=hashlib.sha256(image).hexdigest(),
                                  execution=verify_runtime_execution(device, report))
                    return result
                time.sleep(.05)
                current = _status(device.control(0xc0, 0x8a, index=0x4c4e, length=64, timeout_ms=10000))
            raise TimeoutError('Native OS-image preparation exceeded its deadline')
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--slot', type=int, choices=(0, 1), required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--wait-seconds', type=int, default=180)
    args = parser.parse_args()
    result = prepare(args.directory, args.slot, args.output, wait_seconds=args.wait_seconds)
    print(json.dumps({key: result[key] for key in ('phase', 'slot', 'persistent_writes', 'execution_attempted')}, indent=2))
