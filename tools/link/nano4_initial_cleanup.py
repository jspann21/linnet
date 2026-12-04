"""Developer cleanup of an exact initial CLOSED Nano namespace on Windows.

This is a separate maintenance role, after canonical Apple primary restoration.
It cannot close an OPEN journal or remove a later installation. Ordinary setup
stays gated until physical qualification and the complete lifecycle are ready.
"""
from contextlib import ExitStack
import hashlib
import json
from pathlib import Path
import struct
import time
from datetime import datetime, timezone

from tools.link.apple_dfu import interfaces
from tools.link.nano4_apple_image import authenticate
from tools.link.nano4_boot_backup import _block, _load_monitor, _verify_live_block
from tools.link.nano4_boot_install import _write_fresh
from tools.link.nano4_dfu import _location, _read
from tools.link.nano4_image import encode_boot_block
from tools.link.nano4_monitor import _output, _runtime_artifacts, connect, upload
from tools.link.nano4_vfl import inspect


def _digest(value):
    return (isinstance(value, str) and len(value) == 64 and
            all(c in '0123456789abcdef' for c in value))


def _payload(directory):
    directory = Path(directory)
    manifest = directory / 'monitor.json'
    if manifest.is_symlink() or not 1 <= manifest.stat().st_size <= 65536:
        raise ValueError('Invalid initial cleanup manifest')
    report = json.loads(manifest.read_text(encoding='utf-8'))
    binding = report.get('boot_initial_cleanup')
    if (report.get('format') != 'linnet-n58-initial-closed-cleanup-v2' or
            report.get('target_id') != 'nano4g-n58s' or
            report.get('entry_address') != 0x22000050 or
            report.get('cleanup_status_abi') != 2 or
            report.get('persistent_write_commands') is not True or
            report.get('primary_bank_writes') is not False or
            report.get('media_writes') is not False or
            report.get('ordinary_installation') is not False or
            report.get('physical_block') != 0 or
            report.get('canonical_Apple_primary_required') is not True or
            report.get('all_three_native_preflights_required') is not True or
            report.get('boot_source_preflight') is not True or
            report.get('target_scope') != 'exact-initial-CLOSED-Root-or-Apple-secondary-boot-blocks' or
            report.get('boot_prefix_prepare') or report.get('boot_prefix_restore') or
            not isinstance(binding, dict) or binding.get('namespace_cleanup') is not True or
            binding.get('ownership') != 'initial-closed-no-slots' or binding.get('generation') != 1 or
            not _digest(binding.get('root_sha256')) or
            not isinstance(binding.get('member_frame_sha256'), list) or
            len(binding['member_frame_sha256']) != 3 or
            not all(_digest(h) for h in binding['member_frame_sha256']) or
            not _digest(report.get('build_id')) or not _digest(report.get('sha256')) or
            not _digest(report.get('apple_image_sha256')) or
            type(report.get('bytes')) is not int or not 32 <= report['bytes'] <= 0xffb0 or
            not isinstance(report.get('candidate_chip_families'), list) or
            not report['candidate_chip_families'] or
            not {'exact-initial-CLOSED-namespace-cleanup',
                 'canonical-primary-and-initial-CLOSED-preflight'} <= set(report.get('capabilities', []))):
        raise ValueError('Payload is not the isolated ABI2 initial CLOSED cleanup role')
    return report, _read(directory / 'monitor.bin', report['bytes'], report['sha256'])


def _status(device, *, magic=b'LNN4CLR2'):
    raw = device.control(0xc0, 0xc8, length=64)
    if len(raw) != 64 or raw[:8] != magic:
        raise ValueError('Unexpected initial cleanup status ABI')
    state, status, bank, attempted, admitted, classes = struct.unpack_from('<6I', raw, 8)
    if (state not in (0, 2, 3, 4) or bank not in range(4) or
            attempted & ~14 or admitted & ~7 or classes & ~14 or
            (state in (2, 3, 4) and bank == 0) or
            (state == 3 and status != 1) or
            (state == 4 and status not in (81, 83))):
        raise ValueError('Malformed native initial cleanup status')
    return dict(state=state, status=status, bank=bank, attempted=attempted,
                admitted=admitted, target_classes=classes, preimage_sha256=raw[32:].hex())


def _preflight(device, bank, row, stride, *, progress=None):
    if type(bank) is not int or not 1 <= bank <= 3 or type(row) is not int or not 0 <= row < 1 << 20:
        raise ValueError('Invalid discovered cleanup context')
    raw = device.control(0xc0, 0xbd, value=row & 0xffff,
                         index=bank | ((row >> 16) << 4), length=64, timeout_ms=10000)
    reported = None
    for _ in range(513):
        if len(raw) != 64 or raw[:8] != b'LNN4SRC1':
            raise ValueError('Malformed native cleanup preflight')
        status, source, target, actual_row, actual_stride, page = struct.unpack_from('<6I', raw, 8)
        if (source, target, actual_row) != (0, bank, row) or page > 128:
            raise ValueError('Cleanup preflight selection changed')
        if progress is not None and (status != 2 or page % 16 == 0) and reported != (status, page):
            progress(dict(member=bank, page=page, status=status))
            reported = (status, page)
        if status != 2:
            if status != 1 or actual_stride != stride:
                raise RuntimeError(f'Native initial CLOSED cleanup refused: status {status}')
            return raw[32:].hex()
        raw = device.control(0xc0, 0xbe, length=64, timeout_ms=10000)
    raise TimeoutError('Native cleanup preflight exceeded its bounded inventory')


def _save(root, plan):
    from tools.studio.installer import _save as durable_save
    plan['updated_at'] = datetime.now(timezone.utc).isoformat()
    durable_save(Path(root) / 'cleanup.json', plan, durable=True)


def prepare(directory, payload_directory, output):
    """Make fresh double-read backups before entering the maintenance role."""
    current, _ = _runtime_artifacts(directory)
    payload, _ = _payload(payload_directory)
    root = _output(output)
    root.mkdir(exist_ok=False)
    observed = inspect(directory, root / 'preflight')
    banks = observed['banks']
    if [b['bank'] for b in banks] != [0, 1, 2, 3]:
        raise ValueError('Initial three-member cleanup requires four identical NAND CEs')
    geometry = banks[0]['geometry']
    if (geometry['id_prefix'] not in payload['candidate_chip_families'] or
            geometry['page_bytes'] != 4096 or geometry['pages_per_block'] != 128 or
            geometry['spare_bytes'] not in (128, 218) or
            any(b['geometry'] != geometry or b['chip_id'] != banks[0]['chip_id'] or
                b['independent_reads_match'] is not True or
                b['latest_context']['ways'] != 1 or
                not b['latest_context']['block_zero_listed_in_pool'] or
                b['latest_context']['block_zero_in_ring'] for b in banks)):
        raise ValueError('NAND population or VSVFL ownership is outside the cleanup scope')
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    originals = [_block(root / 'preflight', bank, geometry) for bank in range(4)]
    primary = originals[0]
    logical = b''.join(primary[row * stride + chunk * 538 + 26:
                              row * stride + chunk * 538 + 538]
                       for row in range(128) for chunk in range(3))
    length = 1536 + struct.unpack_from('<I', logical, 16)[0]
    if logical[:8] != b'87202.0\x03' or not 1536 < length <= 1536 + 0x24c00:
        raise ValueError('Restore the complete canonical Apple primary before namespace cleanup')
    image = logical[:length]
    auth = authenticate(image)
    if (auth['apple_signature_verified'] is not True or
            auth['published_installer_hash_match'] is not True or
            auth['sha256'] != payload['apple_image_sha256'] or
            primary != encode_boot_block(image, page_bytes=4096,
                                         spare_bytes=geometry['spare_bytes'], pages_per_block=128)):
        raise ValueError('Primary does not exactly match the canonical authenticated Apple block')
    for bank, data in enumerate(originals):
        if len(data) != stride * 128 or hashlib.sha256(data).hexdigest() != banks[bank]['boot_block_sha256']:
            raise ValueError('Complete physical backup differs from the fresh inspection')
        _write_fresh(root / f'bank-{bank}-before.raw', data)
    _write_fresh(root / 'apple.img1', image)
    plan = dict(format='linnet-n58-initial-cleanup-transaction-v2', phase='prepared',
                target_id='nano4g-n58s', current_build_id=current['build_id'],
                maintenance_build_id=payload['build_id'], maintenance_sha256=payload['sha256'],
                root_sha256=payload['boot_initial_cleanup']['root_sha256'],
                geometry=geometry, chip_id=banks[0]['chip_id'],
                context_rows=[b['latest_context']['block'] * 128 + b['latest_context']['page'] for b in banks],
                before_sha256=[hashlib.sha256(data).hexdigest() for data in originals],
                completed_banks=[], operations=[], persistent_write_attempted=False, persistent_writes=False,
                primary_bank_writes=False, media_writes=False, ordinary_installation=False)
    _save(root, plan)
    return root, plan


def _completed(native, before, bank, digest):
    expected_attempts = before['attempted'] | (0 if before['target_classes'] == 4 else 1 << bank)
    return (native['state'] == 3 and native['status'] == 1 and native['bank'] == bank and
            native['admitted'] == 0 and native['attempted'] == expected_attempts and
            native['preimage_sha256'] == digest and native['target_classes'] == before['target_classes'])


def _begin_once(device, identity, sessions, root, plan, bank, digest, *, status_reader=_status):
    """One C7 only; a timeout needs exact same-live native completion proof."""
    rows = interfaces(pids=(0x1225,))
    if len(rows) != 1:
        raise RuntimeError('Expected one Nano maintenance interface')
    location = _location(rows[0]['path'])
    before = status_reader(device)
    if before['state'] not in (0, 3) or before['admitted'] != 7 or before['target_classes'] not in (2, 4, 8):
        raise ValueError('Fresh complete native ownership admission is required')
    upload(device, bytes.fromhex(digest))
    may_erase = before['target_classes'] != 4
    plan.update(phase='cleanup-request-pending', active_bank=bank, active_preimage_sha256=digest,
                native_before=before,
                persistent_write_attempted=plan.get('persistent_write_attempted', False) or may_erase,
                persistent_writes=None if may_erase else plan.get('persistent_writes', False),
                cleanup_uncertain=True)
    operation = dict(bank=bank, preimage_sha256=digest, native_before=before,
                     may_erase=may_erase, requested_at=datetime.now(timezone.utc).isoformat())
    plan.setdefault('operations', []).append(operation)
    _save(root, plan)
    try:
        answer = device.control(0xc0, 0xc7, value=bank, length=4, timeout_ms=10000)
        if len(answer) != 4 or int.from_bytes(answer, 'little') != 1:
            raise RuntimeError('Native cleanup refused or failed; no erase may be replayed')
        native = status_reader(device)
        if not _completed(native, before, bank, digest):
            raise ValueError('Native cleanup result does not prove this exact operation')
        plan.update(cleanup_uncertain=False, native_after=native, phase='cleanup-native-completed')
        operation.update(native_after=native, native_completed_at=datetime.now(timezone.utc).isoformat())
        _save(root, plan)
        return device
    except OSError as error:
        if getattr(error, 'winerror', None) != 121:
            raise
        device.close()
        plan['transport_timeout'] = dict(winerror=121, request=0xc7, request_repeated=False,
                                         identity=identity, usb_location=location)
        _save(root, plan)
    deadline = time.monotonic() + 40
    while time.monotonic() < deadline:
        candidate = None
        try:
            rows = interfaces(pids=(0x1225,))
            if len(rows) != 1 or _location(rows[0]['path']) != location:
                raise RuntimeError('Cleanup interface is not at the same USB location')
            candidate, current = connect(plan['maintenance_build_id'])
            if current['usb_resets'] != identity['usb_resets'] or current['requests'] <= identity['requests']:
                raise ValueError('Cleanup monitor restarted; fresh recovery admission is required')
            native = status_reader(candidate)
            if not _completed(native, before, bank, digest):
                raise ValueError('Cleanup outcome is uncertain; the erase request must not be repeated')
            plan.update(cleanup_uncertain=False, native_after=native,
                        phase='cleanup-native-completed',
                        transport_recovered=dict(identity=current, request_repeated=False))
            operation.update(native_after=native, native_completed_at=datetime.now(timezone.utc).isoformat())
            _save(root, plan)
            sessions.enter_context(candidate)
            return candidate
        except (OSError, RuntimeError):
            if candidate is not None:
                candidate.close()
            time.sleep(.2)
        except Exception:
            if candidate is not None:
                candidate.close()
            raise
    raise TimeoutError('Cannot prove same-live cleanup completion; do not replay the erase')


def cleanup(directory, payload_directory, output):
    """Fresh transaction only. No resume or erase retry from an old host plan."""
    root, plan = prepare(directory, payload_directory, output)
    return apply_cleanup(root, plan, payload_directory)


def apply_cleanup(root, plan, payload_directory):
    """Consume a fresh prepared backup; all write admission is reopened natively."""
    payload, code = _payload(payload_directory)
    if (plan.get('format') != 'linnet-n58-initial-cleanup-transaction-v2' or
            plan.get('phase') != 'prepared' or plan.get('target_id') != 'nano4g-n58s' or
            plan.get('completed_banks') or plan.get('operations') or
            plan.get('persistent_write_attempted') is not False or
            plan.get('maintenance_build_id') != payload['build_id'] or
            plan.get('maintenance_sha256') != payload['sha256'] or
            plan.get('root_sha256') != payload['boot_initial_cleanup']['root_sha256']):
        raise ValueError('A fresh exact initial CLOSED cleanup preparation is required')
    root = _output(root)
    stride = plan['geometry']['page_bytes'] + plan['geometry']['spare_bytes']
    originals = [_read(root / f'bank-{bank}-before.raw', stride * 128, digest)
                 for bank, digest in enumerate(plan['before_sha256'])]
    expected = list(originals)
    blank = b'\xff' * (stride * 128)
    pending = [bank for bank in (3, 2, 1) if expected[bank] != blank]
    plan['already_blank_banks'] = [bank for bank in (3, 2, 1) if expected[bank] == blank]
    try:
        plan.update(phase='loading-maintenance',
                    identity=_load_monitor(plan['current_build_id'], payload, code))
        _save(root, plan)
        device, identity = connect(payload['build_id'])
        with ExitStack() as sessions:
            sessions.enter_context(device)
            def inventory(bank):
                # Every operation consumes all three admissions. Reopen the
                # entire inventory, including members already made blank, with
                # the intended target last. No fourth duplicate scan is needed.
                for member in [n for n in (1, 2, 3) if n != bank] + [bank]:
                    plan.update(phase='checking-secondary-inventory', inventory=dict(member=member, page=0))
                    _save(root, plan)
                    print(f'Cleanup target {bank}: checking member {member}', flush=True)
                    def progress(update):
                        plan['inventory'] = update
                        _save(root, plan)
                    digest = _preflight(device, member, plan['context_rows'][member], stride, progress=progress)
                    if digest != hashlib.sha256(expected[member]).hexdigest():
                        raise ValueError('Native preimage differs from the durable complete backup')
                return digest
            if not pending:
                inventory(3)
                for member in range(4):
                    _verify_live_block(device, member, expected[member], stride)
                plan.update(completed_banks=[3, 2, 1], persistent_writes=False)
            for bank in pending:
                digest = inventory(bank)
                device = _begin_once(device, identity, sessions, root, plan, bank, digest)
                print(f'Cleanup target {bank}: native blank check complete; reading back all four blocks', flush=True)
                expected[bank] = blank
                for member in range(4):
                    _verify_live_block(device, member, expected[member], stride)
                _write_fresh(root / f'bank-{bank}-after.raw', expected[bank])
                plan['completed_banks'] = [n for n in (3, 2, 1) if expected[n] == blank]
                plan.update(phase='secondary-blank-verified',
                            persistent_writes=bool(plan['persistent_write_attempted']))
                operation = plan['operations'][-1]
                operation.update(all_four_readback_verified_at=datetime.now(timezone.utc).isoformat(),
                                 all_four_sha256=[hashlib.sha256(data).hexdigest() for data in expected])
                from tools.studio.installer import _save as durable_save
                durable_save(root / f'bank-{bank}-verified.json', operation, replace=False, durable=True)
                _save(root, plan)
                print(f'Cleanup target {bank}: all four physical blocks verified', flush=True)
                # The next timeout comparison must use a current request count.
                from tools.link.nano4_monitor import hello
                identity = hello(device, payload['build_id'])
            for bank in plan['already_blank_banks']:
                _write_fresh(root / f'bank-{bank}-after.raw', expected[bank])
        plan.update(phase='initial-namespace-cleaned-verified', primary_unchanged=True,
                    all_secondary_blocks_blank=True)
        return plan
    except Exception as error:
        plan.update(phase='recovery-required', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        _save(root, plan)
