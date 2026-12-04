"""Capture passive ARM1176/timer state for the Nano native HAL admission."""
import argparse
import json
from pathlib import Path
import struct
import time

from tools.link.nano4_memory import verify_runtime_execution
from tools.link.nano4_monitor import _runtime_artifacts, _output, connect


def _decode(raw):
    if len(raw) != 64 or raw[:8] != b'LNN4CPU1':
        raise RuntimeError('Unexpected native platform response')
    names = ('cpu', 'cache_type', 'control', 'vectors', 'clock_gate1', 'clock_gate4',
             'clock16', 'timer_accessible', 'timer_control', 'timer_command',
             'timer_prescale', 'timer_reload', 'timer_count_before', 'timer_count_after')
    result = dict(zip(names, struct.unpack_from('<14I', raw, 8)))
    if result['cpu'] & 0xff0ffff0 != 0x410fb760 or result['timer_accessible'] not in (0, 1):
        raise RuntimeError('Native platform response has an invalid CPU or timer envelope')
    return result


def capture(directory, output):
    report, _ = _runtime_artifacts(directory)
    if 'read-native-platform-registers' not in report.get('capabilities', []):
        raise ValueError('This runtime has no passive native platform probe')
    destination = _output(output)
    result = dict(format='linnet-n58-native-platform-observation-v1', phase='selected',
                  persistent_writes=False, clock_changes=False, timer_changes=False,
                  cache_changes=False, observations=[])
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    try:
        device, result['identity'] = connect(report['build_id'])
        with device:
            for _ in range(2):
                before = time.monotonic_ns()
                raw = device.control(0xc0, 0x8b, length=64)
                after = time.monotonic_ns()
                result['observations'].append(dict(host_before_ns=before, host_after_ns=after,
                                                   registers=_decode(raw)))
                if len(result['observations']) == 1:
                    time.sleep(1)
            first, second = result['observations']
            a, b = first['registers'], second['registers']
            if a['timer_accessible'] and b['timer_accessible']:
                elapsed = (second['host_before_ns'] + second['host_after_ns'] -
                           first['host_before_ns'] - first['host_after_ns']) / 2e9
                ticks = (b['timer_count_after'] - a['timer_count_after']) & 0xffffffff
                result.update(timer_delta_ticks=ticks, host_midpoint_elapsed_seconds=elapsed,
                              approximate_timer_hz=ticks / elapsed)
            if report['format'] == 'linnet-n58-sdram-monitor-v1':
                result['execution'] = verify_runtime_execution(device, report)
            result['phase'] = 'captured'
            return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = capture(args.directory, args.output)
    print(json.dumps({key: result[key] for key in ('phase', 'approximate_timer_hz') if key in result}, indent=2))
