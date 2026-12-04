"""Control Linnet's on-device Nano read-only storage reconstruction on Windows.

Only generic commands are uploaded; contexts and maps are reconstructed from
NAND by the Nano. No host-supplied map, NAND writes or unit identifiers.
"""
import argparse
import hashlib
import json
from pathlib import Path
import secrets
import struct
import time
import zlib

from tools.link.nano4_ftl import ram_session
from tools.link.nano4_memory import verify_runtime_execution
from tools.link.nano4_monitor import _runtime_artifacts, _output, connect, _hardware_idle
from tools.link.nano4_volume import UnmappedPage, probe_layout


def status(raw):
    if raw[:8] != b'LNN4VOL1':
        raise RuntimeError('Unexpected native volume status')
    fields = struct.unpack_from('<14I', raw, 8)
    result = dict(zip(('phase', 'error', 'chip_count', 'usable_superblocks', 'pages_per_superblock',
                       'completed_blocks', 'log_count', 'log_index', 'log_page', 'hardware_status',
                       'corrected_bits', 'cached_page', 'cached_sequence', 'context_position'), fields))
    result['context_bank'] = result['context_position'] & 255
    result['context_block'] = result['context_position'] >> 8
    phases=('off','seed','rings','endpoints','logs','ready','failed','controls',
            'references','reconcile','factory','free-audit','factory-audit','initial-audit')
    if result['phase'] >= len(phases):
        raise RuntimeError('Unknown native volume state')
    result['phase_name']=phases[result['phase']]
    return result


class NativeTranslation:
    def __init__(self, directory, receipt_directory=None):
        self.report, _ = _runtime_artifacts(directory)
        if 'native-readonly-volume' not in self.report.get('capabilities', []):
            raise ValueError('This runtime has no native read-only volume mapper')
        self.token = secrets.randbelow(0xffffffff) + 1
        self.logical_pages = 0
        self.scan_hash = self.report['sha256']
        self.receipt = None
        if receipt_directory is not None:
            path = _output(receipt_directory) / 'manifest.json'
            if path.is_symlink() or not 1 <= path.stat().st_size <= 4 * 1024 * 1024:
                raise ValueError('Invalid native volume receipt')
            raw = path.read_bytes()
            receipt = json.loads(raw)
            if (receipt.get('format') != 'linnet-n58-native-volume-v1' or
                    receipt.get('phase') != 'native-volume-ready' or
                    receipt.get('identity', {}).get('build_id') != self.report['build_id']):
                raise ValueError('Native volume receipt differs from this runtime')
            self.receipt = receipt
            self.token = int(receipt['ram_session'], 16)
            self.logical_pages = receipt['logical_pages']
            self.scan_hash = hashlib.sha256(raw).hexdigest()

    def admit(self, device):
        ram_session(device, self.token)
        current = status(device.control(0xc0, 0x84, length=64))
        if (current['phase'] != 5 or current['error'] or current['chip_count'] not in (2, 4) or
                current['pages_per_superblock'] != 128 * current['chip_count'] or
                not 23 < current['usable_superblocks'] <= 8192):
            raise RuntimeError('Native volume is not ready with an admitted geometry')
        pages = (current['usable_superblocks'] - 23) * current['pages_per_superblock']
        if self.logical_pages and self.logical_pages != pages:
            raise RuntimeError('Native volume geometry changed')
        self.logical_pages = pages
        return current

    def filesystem(self, device):
        if 'automatic-readonly-fat32' not in self.report.get('capabilities', []):
            raise ValueError('This runtime has no automatic native filesystem reader')
        ram_session(device, self.token)
        raw = device.control(0xc0, 0x88, length=64, timeout_ms=10000)
        if raw[:8] != b'LNN4FAT1':
            raise RuntimeError('Unexpected native filesystem response')
        phase, error, offset, size, entries, clusters, total_clusters, sector_bytes, present, mounted, reads = struct.unpack_from('<IiQQ7I', raw, 8)
        if phase > 10 or present > 1 or mounted > 2:
            raise RuntimeError('Unknown native filesystem state')
        return dict(phase=phase, error=error, volume_byte_offset=offset, volume_bytes=size,
                    root_entries=entries, root_clusters=clusters, clusters=total_clusters,
                    bytes_per_sector=sector_bytes, linnet_directory_present=bool(present),
                    mounted=mounted, root_sectors=reads, persistent_writes=False)

    def initialize(self, device, output, *, observe_only=False):
        if observe_only and 'automatic-readonly-volume' not in self.report.get('capabilities', []):
            raise ValueError('Observe-only admission requires automatic storage reconstruction')
        root = _output(output)
        root.mkdir(exist_ok=False)
        result = dict(format='linnet-n58-native-volume-v1', phase='selected',
                      persistent_writes=False, host_map_supplied=False,
                      ram_session=f'{self.token:08x}', observations=[],
                      host_start_or_poll_commands=not observe_only)
        def save():
            (root / 'manifest.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        save()
        try:
            if not observe_only:
                _hardware_idle(device, self.report)
            ram_session(device, self.token, claim=True)
            from tools.link.nano4_monitor import hello
            result['identity'] = hello(device, self.report['build_id'])
            current = status(device.control(0xc0, 0x84, value=0 if observe_only else 0x4c4e,
                                            length=64, timeout_ms=10000))
            deadline = time.monotonic() + 1200
            previous = None
            while time.monotonic() < deadline:
                marker = (current['phase'], current['context_bank'], current['context_block']) if current['phase'] < 3 else (
                    current['phase'], current['completed_blocks'] // 64, current['log_index'], current['log_page'] // 64)
                if marker != previous or current['phase'] in (5, 6):
                    result['observations'].append(current)
                    save()
                    print('Native volume:', current['phase'], 'bank', current['context_bank'],
                          'block', current['context_block'], 'endpoints', current['completed_blocks'],
                          'log', current['log_index'], current['log_page'], flush=True)
                    previous = marker
                if current['phase'] == 6:
                    raise RuntimeError(f'Native volume admission failed: error {current["error"]}, hardware {current["hardware_status"]}')
                if current['phase'] == 5:
                    self.admit(device)
                    result.update(phase='native-volume-ready', logical_pages=self.logical_pages,
                                  final_status=current, execution=verify_runtime_execution(device, self.report))
                    if 'automatic-readonly-fat32' in self.report.get('capabilities', []):
                        while time.monotonic() < deadline:
                            filesystem = self.filesystem(device)
                            if filesystem['phase'] == 10:
                                raise RuntimeError(f'Native filesystem admission failed: {filesystem["error"]}')
                            if filesystem['phase'] == 9:
                                result['filesystem'] = filesystem
                                break
                            time.sleep(0.1)
                        else:
                            raise TimeoutError('Native filesystem admission exceeded its bounded deadline')
                    save()
                    self.receipt = result
                    self.scan_hash = hashlib.sha256((root / 'manifest.json').read_bytes()).hexdigest()
                    return result
                ram_session(device, self.token)
                if observe_only:
                    time.sleep(0.1)
                    current = status(device.control(0xc0, 0x84, length=64, timeout_ms=10000))
                else:
                    current = status(device.control(0xc0, 0x85, value=8, index=0x4c4e, length=64, timeout_ms=10000))
            raise TimeoutError('Native read-only storage reconstruction exceeded its bounded deadline')
        except Exception as error:
            result.update(phase='failed', error_type=type(error).__name__, error=str(error))
            raise
        finally:
            save()

    def lookup(self, device, lpn):
        if type(lpn) is not int or not 0 <= lpn < self.logical_pages:
            raise ValueError('Logical page is outside the native volume')
        ram_session(device, self.token)
        raw = device.control(0xc0, 0x87, value=lpn & 0xffff, index=lpn >> 16, length=64)
        if raw[:8] != b'LNN4MAP1':
            raise RuntimeError('Unexpected native mapping response')
        code, actual, block, page, sequence, pages, bank, row = struct.unpack_from('<8I', raw, 8)
        if code not in (1, 65) or actual != lpn or pages != self.logical_pages:
            raise RuntimeError(f'Native logical mapping failed: status {code}')
        return dict(status=code, lpn=lpn, virtual_block=block, vpage=page, sequence=sequence, bank=bank, row=row)

    def read_page(self, device, lpn):
        if type(lpn) is not int or not 0 <= lpn < self.logical_pages:
            raise ValueError('Logical page is outside the native volume')
        ram_session(device, self.token)
        raw = device.control(0xc0, 0x86, value=lpn & 0xffff, index=lpn >> 16, length=64, timeout_ms=10000)
        if raw[:8] != b'LNN4VIO1':
            raise RuntimeError('Unexpected native logical-read response')
        code, actual, count, crc = struct.unpack_from('<4I', raw, 8)
        if code == 65:
            raise UnmappedPage('Logical page has no native base or log copy')
        if code != 1 or actual != lpn or count != 4096:
            raise RuntimeError(f'Native logical read failed: status {code}')
        data = b''.join(device.control(0xc0, 0x56, value=n, length=64) for n in range(0, 4096, 64))
        if zlib.crc32(data) != crc:
            raise RuntimeError('Native logical-page transfer CRC differs')
        ram_session(device, self.token)
        return data

    def read_bytes(self, device, offset, count):
        if (any(type(n) is not int for n in (offset, count)) or offset < 0 or
                not 1 <= count <= 65536 or offset + count > self.logical_pages * 4096):
            raise ValueError('Logical byte read exceeds the native volume')
        first, last = offset // 4096, (offset + count - 1) // 4096
        data = b''.join(self.read_page(device, lpn) for lpn in range(first, last + 1))
        return data[offset % 4096:offset % 4096 + count]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--receipt-directory', type=Path)
    parser.add_argument('--probe-layout', action='store_true')
    parser.add_argument('--abort', action='store_true')
    parser.add_argument('--observe-only', action='store_true')
    args = parser.parse_args()
    if args.probe_layout and not args.receipt_directory:
        parser.error('--probe-layout requires --receipt-directory')
    translation = NativeTranslation(args.directory, args.receipt_directory)
    device, _ = connect(translation.report['build_id'])
    with device:
        if args.abort:
            result = status(device.control(0xc0, 0x84, value=0x4e4c, length=64))
            with _output(args.output).open('x', encoding='utf-8') as stream:
                stream.write(json.dumps(result, indent=2) + '\n')
        elif args.probe_layout:
            result = probe_layout(translation, device, args.output)
        else:
            result = translation.initialize(device, args.output, observe_only=args.observe_only)
    print(json.dumps({k: result[k] for k in ('phase', 'logical_pages', 'root_entries') if k in result}, indent=2))
