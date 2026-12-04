"""Windows bring-up of a verified Apple copy on a secondary Nano boot block.

This developer path cannot erase/program the primary bank. Ordinary setup
remains disabled. The read-only launcher refuses this maintenance payload.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import time
import tomllib
import zlib

from tools.link.nano4_apple_image import authenticate
from tools.link.nano4_dfu import _location, _read
from tools.link.apple_dfu import interfaces
from tools.link.nano4_image import encode_boot_block
from tools.link.nano4_monitor import _artifacts, _output, connect, raw_page, upload
from tools.link.nano4_vfl import inspect
from tools.studio.targets import ROOT


def _maintenance(directory):
    directory = Path(directory)
    path = directory / 'monitor.json'
    if path.is_symlink() or not 1 <= path.stat().st_size <= 65536:
        raise ValueError('Invalid backup payload manifest')
    report = json.loads(path.read_text(encoding='utf-8'))
    if (report.get('format') != 'linnet-n58-boot-backup-v1' or
            report.get('boot_initial_cleanup') is not None or
            report.get('boot_source_preflight') is True or
            report.get('target_id') != 'nano4g-n58s' or report.get('entry_address') != 0x22000050 or
            report.get('persistent_write_commands') is not True or
            report.get('primary_bank_writes') is not False or report.get('physical_block') != 0 or
            type(report.get('bytes')) is not int or not 32 <= report['bytes'] <= 0xffb0 or
            len(bytes.fromhex(report.get('build_id', ''))) != 32):
        raise ValueError('Invalid secondary-only backup payload identity or bounds')
    return report, _read(directory / 'monitor.bin', report['bytes'], report['sha256'])


def _block(directory, bank, geometry):
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    return b''.join((directory / f'bank-{bank}-row-{row:06x}.bin').read_bytes()[:stride]
                    for row in range(geometry['pages_per_block']))


class NoAppleBackupCandidate(ValueError):
    """Read-only inventory completed; no backup writer was loaded or called."""


def prepare(directory, payload_directory, output):
    payload, _ = _maintenance(payload_directory)
    current, _ = _artifacts(directory)
    destination = _output(output)
    destination.mkdir(exist_ok=False)
    observed = inspect(directory, destination / 'preflight')
    banks = observed['banks']
    policy = tomllib.loads((ROOT / 'targets/nano4g-n58s/nand.toml').read_text(encoding='utf-8'))
    geometry = banks[0]['geometry']
    family = geometry['id_prefix']
    if (family not in policy['boot_backup_research']['candidate_chip_families'] or
            family not in payload.get('candidate_chip_families', []) or
            geometry['page_bytes'] != 4096 or geometry['pages_per_block'] != 128):
        raise ValueError('This NAND family has no admitted backup experiment')
    primary = _block(destination / 'preflight', 0, geometry)
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    logical = b''.join(primary[row * stride + chunk * 538 + 26:
                               row * stride + chunk * 538 + 538]
                       for row in range(128) for chunk in range(3))
    if logical[:8] != b'87202.0\x03':
        raise ValueError('Primary boot block is not the original Apple image')
    length = 1536 + struct.unpack_from('<I', logical, 16)[0]
    if not 1536 < length <= 1536 + 0x24c00:
        raise ValueError('Apple image exceeds the admitted boot bounds')
    image = logical[:length]
    authentication = authenticate(image)
    if not authentication['apple_signature_verified'] or not authentication['published_installer_hash_match']:
        raise ValueError('Original Apple firmware does not match the published version gate')
    if authentication['sha256'] != payload['apple_image_sha256']:
        raise ValueError('Backup payload expects a different Apple firmware image')
    encoded = encode_boot_block(image, page_bytes=geometry['page_bytes'],
                                spare_bytes=geometry['spare_bytes'], pages_per_block=128)
    if encoded != primary:
        raise ValueError('Original complete physical boot block differs from the independent encoder')
    eligible = [b for b in banks if b['bank'] > 0 and b['latest_context']['ways'] == 1 and
                  b['latest_context']['block_zero_listed_in_pool'] and
                  not b['latest_context']['block_zero_in_ring']]
    copies = [b for b in eligible if _block(destination / 'preflight', b['bank'], geometry) == primary]
    candidates = copies or [b for b in eligible if b['boot_block_fully_erased']]
    if not candidates:
        raise NoAppleBackupCandidate('No exact Apple copy or completely erased verified secondary boot block is available. '
            'The read-only capture is saved; inspect remaining native records before reinstalling.')
    selected = min(candidates, key=lambda b: b['bank'])
    context = selected['latest_context']
    plan = dict(format='linnet-n58-apple-backup-plan-v1', phase='prepared',
                target_id='nano4g-n58s', current_build_id=current['build_id'],
                maintenance_build_id=payload['build_id'], maintenance_sha256=payload['sha256'],
                geometry=geometry, bank=selected['bank'], physical_block=0,
                context_row=context['block'] * 128 + context['page'],
                primary_block_sha256=hashlib.sha256(primary).hexdigest(),
                selected_original_sha256=selected['boot_block_sha256'],
                apple_image_sha256=authentication['sha256'], apple_authentication=authentication,
                reuse_existing_copy=bool(copies),
                primary_bank_writes=False, persistent_writes=False,
                persistent_write_attempted=False, completed_pages=[])
    (destination / 'apple.img1').write_bytes(image)
    (destination / 'primary-original.raw').write_bytes(primary)
    (destination / 'selected-original.raw').write_bytes(_block(destination / 'preflight', selected['bank'], geometry))
    (destination / 'plan.json').write_text(json.dumps(plan, indent=2) + '\n', encoding='utf-8')
    return destination, plan, encoded


def _load_monitor(current, payload, code):
    from tools.link.nano4_monitor import register_readout
    register_readout(payload, code)
    rows = interfaces(pids=(0x1225,))
    if len(rows) != 1:
        raise RuntimeError('Expected one Nano monitor before the SRAM transition')
    location = _location(rows[0]['path'])
    device, _ = connect(current)
    with device:
        upload(device, code)
        crc = zlib.crc32(code)
        device.control(0x40, 0x57, value=crc & 0xffff, index=crc >> 16)
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        try:
            rows = interfaces(pids=(0x1225,))
            if len(rows) != 1 or _location(rows[0]['path']) != location:
                time.sleep(.2)
                continue
            device, identity = connect(payload['build_id'])
            device.close()
            return identity
        except (OSError, RuntimeError):
            time.sleep(.2)
    raise TimeoutError('Secondary-only maintenance monitor did not complete its handshake')


def _admit(device, plan):
    row, bank = plan['context_row'], plan['bank']
    status = int.from_bytes(device.control(0xc0, 0x63, value=row & 0xffff,
                             index=bank | ((row >> 16) << 2), length=4, timeout_ms=10000), 'little')
    if status not in (1, 2):
        raise RuntimeError(f'Native secondary boot-block admission refused: status {status}')
    return status


def _program(device, plan, encoded, save):
    stride = plan['geometry']['page_bytes'] + plan['geometry']['spare_bytes']
    for page in range(128):
        expected = encoded[page * stride:(page + 1) * stride]
        upload(device, expected[:1614])
        status = int.from_bytes(device.control(0xc0, 0x64, value=page, index=plan['bank'],
                                               length=4, timeout_ms=10000), 'little')
        if status != 1:
            raise RuntimeError(f'Native Apple backup copy failed at page {page}: status {status}')
        first = raw_page(device, plan['bank'], page)[:stride]
        second = raw_page(device, plan['bank'], page)[:stride]
        if first != expected or second != expected:
            raise RuntimeError(f'Independent complete physical readback differs at page {page}')
        plan['completed_pages'].append(dict(page=page, sha256=hashlib.sha256(first).hexdigest(),
                                             independent_reads_match=True))
        save()
        if page % 16 == 15:
            print(f'Apple backup: {page + 1}/128 pages verified', flush=True)


class PhysicalReadbackMismatch(RuntimeError):
    """Keep both bounded physical reads for diagnosis before rollback."""
    def __init__(self, bank, page, expected, first, second):
        super().__init__(f'Complete physical block comparison failed: bank {bank}, page {page}')
        self.bank, self.page = bank, page
        self.expected, self.first, self.second = expected, first, second


def _verify_live_block(device, bank, expected, stride):
    for page in range(128):
        wanted = expected[page * stride:(page + 1) * stride]
        first = raw_page(device, bank, page)[:stride]
        second = raw_page(device, bank, page)[:stride]
        if first != wanted or second != wanted:
            raise PhysicalReadbackMismatch(bank, page, wanted, first, second)


def backup(directory, payload_directory, output, *, plan_only=False, return_to_inspection=False):
    if type(return_to_inspection) is not bool:
        raise ValueError('Read-only monitor return policy must be explicit')
    inspection, inspection_code = _artifacts(directory)
    destination, plan, encoded = prepare(directory, payload_directory, output)
    if plan_only:
        return plan
    payload, code = _maintenance(payload_directory)
    def save():
        (destination / 'plan.json').write_text(json.dumps(plan, indent=2) + '\n', encoding='utf-8')
    try:
        plan.update(phase='loading-maintenance', identity=_load_monitor(plan['current_build_id'], payload, code))
        save()
        device, _ = connect(payload['build_id'])
        with device:
            admission = _admit(device, plan)
            if admission != (2 if plan['reuse_existing_copy'] else 1):
                raise RuntimeError('Live secondary boot block differs from the freshly inspected backup plan')
            stride = plan['geometry']['page_bytes'] + plan['geometry']['spare_bytes']
            if plan['reuse_existing_copy']:
                plan['phase'] = 'verifying-existing-apple-copy';save()
                _verify_live_block(device, plan['bank'], encoded, stride)
                plan['verified_existing_pages'] = 128
            else:
                plan.update(phase='copying-apple', persistent_write_attempted=True, persistent_writes=None);save()
                _program(device, plan, encoded, save)
            _verify_live_block(device, 0, encoded, stride)
        plan.update(phase='apple-backup-verified', backup_block_sha256=hashlib.sha256(encoded).hexdigest(),
                    persistent_writes=not plan['reuse_existing_copy'], primary_bank_writes=False, primary_unchanged=True)
        save()
        if return_to_inspection:
            # Only a fully read-back successful copy can leave maintenance.
            # A write/USB failure above never reloads over uncertain NAND work.
            plan['inspection_return'] = _load_monitor(payload['build_id'], inspection, inspection_code)
            plan['readonly_monitor_restored'] = True
        return plan
    except Exception as error:
        plan.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


def refresh(plan_directory, payload_directory, receipt):
    """Erase and replace an already verified secondary Apple copy."""
    root = _output(plan_directory)
    path = root / 'plan.json'
    if path.is_symlink() or not 1 <= path.stat().st_size <= 131072:
        raise ValueError('Invalid Apple backup record')
    original = json.loads(path.read_text(encoding='utf-8'))
    payload, _ = _maintenance(payload_directory)
    geometry = original.get('geometry', {})
    if (original.get('format') != 'linnet-n58-apple-backup-plan-v1' or
            original.get('phase') != 'apple-backup-verified' or
            original.get('target_id') != 'nano4g-n58s' or
            original.get('primary_bank_writes') is not False or
            original.get('apple_image_sha256') != payload['apple_image_sha256'] or
            type(original.get('bank')) is not int or not 1 <= original['bank'] < 4 or
            geometry.get('page_bytes') != 4096 or geometry.get('pages_per_block') != 128 or
            geometry.get('spare_bytes') not in (128, 218) or
            geometry.get('id_prefix') not in payload.get('candidate_chip_families', [])):
        raise ValueError('Backup record does not admit secondary refresh')
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    encoded = _read(root / 'primary-original.raw', stride * 128, original['primary_block_sha256'])
    image = (root / 'apple.img1').read_bytes()
    authenticated = authenticate(image)
    if not authenticated['apple_signature_verified'] or authenticated['sha256'] != payload['apple_image_sha256']:
        raise ValueError('Original Apple image authentication failed')
    if encoded != encode_boot_block(image, page_bytes=4096, spare_bytes=geometry['spare_bytes'], pages_per_block=128):
        raise ValueError('Physical backup differs from the authenticated Apple image')
    destination = _output(receipt)
    result = dict(original, phase='selected-secondary-refresh', completed_pages=[],
                  persistent_write_attempted=False, persistent_writes=False,
                  previous_maintenance_build_id=original['maintenance_build_id'],
                  maintenance_build_id=payload['build_id'], maintenance_sha256=payload['sha256'])
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    try:
        device, identity = connect(payload['build_id'])
        result['identity'] = identity
        with device:
            _verify_live_block(device, 0, encoded, stride)
            _verify_live_block(device, original['bank'], encoded, stride)
            if _admit(device, original) != 2:
                raise RuntimeError('Expected the verified Apple copy before secondary refresh')
            result.update(phase='erasing-secondary-copy', persistent_write_attempted=True, persistent_writes=None);save()
            status = int.from_bytes(device.control(0xc0, 0x65, index=original['bank'],
                                                   length=4, timeout_ms=10000), 'little')
            if status != 1:
                raise RuntimeError(f'Native secondary erase failed: status {status}')
            _verify_live_block(device, 0, encoded, stride)
            _verify_live_block(device, original['bank'], b'\xff' * len(encoded), stride)
            result.update(phase='restoring-secondary-copy', erase_readback_verified=True);save()
            _program(device, result, encoded, save)
            _verify_live_block(device, 0, encoded, stride)
        result.update(phase='secondary-refresh-verified', persistent_writes=True,
                      primary_unchanged=True, backup_block_sha256=hashlib.sha256(encoded).hexdigest())
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path)
    parser.add_argument('--plan-directory', type=Path)
    parser.add_argument('--payload-directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--plan-only', action='store_true')
    mode.add_argument('--copy-apple', action='store_true')
    mode.add_argument('--refresh-backup', action='store_true')
    args = parser.parse_args()
    if args.refresh_backup:
        if not args.plan_directory:
            parser.error('--refresh-backup requires --plan-directory')
        result = refresh(args.plan_directory, args.payload_directory, args.output)
    else:
        if not args.directory:
            parser.error('--directory is required for fresh read-only preflight')
        result = backup(args.directory, args.payload_directory, args.output, plan_only=args.plan_only)
    print(json.dumps({key: result[key] for key in ('phase', 'bank', 'primary_bank_writes')}, indent=2))
