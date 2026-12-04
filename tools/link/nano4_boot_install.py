"""Developer standalone-boot transaction and Apple restoration on Windows.

Only a build-pinned read-only first stage is admitted. A verified secondary
Apple copy and fresh VSVFL metadata are required before primary replacement.
This does not enable ordinary Media Manager installation.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import time
import zlib
from contextlib import ExitStack

from tools.link.nano4_apple_image import authenticate
from tools.link.nano4_boot_backup import _block, _load_monitor, _verify_live_block, PhysicalReadbackMismatch
from tools.link.nano4_dfu import _candidate_image, _location, _query, _read
from tools.link.apple_dfu import interfaces
from tools.link.nano4_image import boot_ecc, encode_boot_block
from tools.link.nano4_monitor import _runtime_artifacts, _boot_artifacts, _hardware_idle, _output, connect, upload
from tools.link.nano4_vfl import inspect


def _payload(directory):
    directory = Path(directory)
    path = directory / 'monitor.json'
    if path.is_symlink() or not 1 <= path.stat().st_size <= 65536:
        raise ValueError('Invalid primary maintenance manifest')
    report = json.loads(path.read_text(encoding='utf-8'))
    if (report.get('format') != 'linnet-n58-boot-install-v1' or
            report.get('target_id') != 'nano4g-n58s' or report.get('entry_address') != 0x22000050 or
            report.get('persistent_write_commands') is not True or
            report.get('primary_bank_writes') is not True or report.get('physical_block') != 0 or
            type(report.get('bytes')) is not int or not 32 <= report['bytes'] <= 0xffb0 or
            len(bytes.fromhex(report.get('build_id', ''))) != 32):
        raise ValueError('Invalid primary maintenance payload identity or bounds')
    return report, _read(directory / 'monitor.bin', report['bytes'], report['sha256'])


def _status(device):
    raw = device.control(0xc0, 0x6a, length=64)
    status, next_page, state, last_page = struct.unpack_from('<4I', raw)
    return dict(status=status, next_page=next_page, state=state, last_page=last_page,
                page_sha256=raw[16:48].hex(), hardware_status=struct.unpack_from('<I', raw, 48)[0])


def _result(device, request, **kwargs):
    return int.from_bytes(device.control(0xc0, request, length=4, timeout_ms=10000, **kwargs), 'little')


def _save(root, plan):
    from tools.studio.installer import _save as durable_save
    durable_save(Path(root) / 'transaction.json', plan, durable=True)


def _write_fresh(path, data):
    import os
    with Path(path).open('xb') as writer:
        writer.write(data);writer.flush();os.fsync(writer.fileno())


def _check_stage(payload,source,stage,image,packed,*,restore=False):
    """Offline prebuilt/template consistency; no device admission or writes."""
    canonical_image,canonical_packed=image,packed
    guarded=payload.get('guarded_primary_replacement')
    if guarded is not None:
        from tools.link.nano4_recovery_installation import inspect as inspect_recovery
        binding=stage.get('installation_binding')
        if (not isinstance(guarded,dict) or stage.get('guarded_recovery_source') is not True or
                stage.get('recovery_only') is not True or not isinstance(binding,dict) or
                binding.get('format')!='linnet-n58-recovery-installation-v2' or
                'exact-bound-recovery-first-stage' not in payload.get('capabilities',[]) or
                type(binding.get('offset_in_packed')) is not int or
                binding.get('offset_in_image')!=binding['offset_in_packed'] or
                not 0<=binding['offset_in_packed']<=len(packed)-256):
            raise ValueError('Expected the exact private bound INS2 recovery image')
        at=binding['offset_in_packed'];descriptor=packed[at:at+256];info=inspect_recovery(descriptor)
        if (image[at:at+256]!=descriptor or info['sha256']!=guarded.get('descriptor_sha256') or
                info['installation_id']!=binding.get('installation_id')):
            raise ValueError('Guarded recovery descriptor differs from the frozen artifact')
    elif stage.get('installation_binding') is not None:
        from tools.studio.nano4_binding import canonicalize_first_stage
        canonical_image,canonical_packed=canonicalize_first_stage(stage,image,packed)
        template=payload.get('installation_template');binding=stage['installation_binding']
        if ('prebuilt-bound-first-stage-maintenance' not in payload.get('capabilities',[]) or
                not isinstance(template,dict) or template.get('descriptor')!=binding.get('template_descriptor') or
                template.get('offset_in_image')!=binding.get('offset_in_image') or
                template.get('offset_in_packed')!=binding.get('offset_in_packed')):
            raise ValueError('Maintenance does not admit this prebuilt binding template')
    elif stage.get('installation_template') is not None and not restore:
        raise ValueError('Bind the prebuilt installation template before installation')
    if (payload['first_stage_sha256']!=hashlib.sha256(canonical_image).hexdigest() or
            payload['packed_sha256']!=hashlib.sha256(canonical_packed).hexdigest() or
            payload['first_stage_boot_block_sha256']!=hashlib.sha256(canonical_image.ljust(128*1536,b'\0')).hexdigest() or
            payload['first_stage_monitor_build_id']!=source['build_id']):
        raise ValueError('Maintenance payload is pinned to a different first-stage build')


def prepare(directory, payload_directory, stage_directory, backup_directory, output, *, restore=False,
            stage_monitor_directory=None, development_ram_receipt=None, native_observation_report=None):
    current, _ = _runtime_artifacts(directory)
    device, _ = connect(current['build_id'])
    with device:
        _hardware_idle(device, current)
    payload, _ = _payload(payload_directory)
    source_directory = stage_monitor_directory or directory
    source, stage, image = _candidate_image(source_directory, stage_directory)
    runtime, _ = _boot_artifacts(source_directory)
    if native_observation_report is not None and (
            'native-readonly-development-boot' not in runtime.get('capabilities', [])):
        raise ValueError('Portable native observation is only for the private development OS')
    native_report_path = native_observation_report or runtime.get('development_image', {}).get('source_build_report')
    if 'native-readonly-development-boot' in runtime.get('capabilities', []):
        from tools.link.nano4_native_os import _image
        native, native_code, readonly = _image(native_report_path)
        binding = runtime['development_image']
        header = bytes.fromhex(binding['header'])
        if (native['build_id'] != binding['build_id'] or len(header) != 128 or
                len(native_code) + 128 != binding['bytes'] or
                hashlib.sha256(header + native_code).hexdigest() != binding['sha256']):
            raise ValueError('Native observation inputs differ from the exact loader-bound OS')
    development_proof = None
    if not restore and 'native-readonly-development-boot' in runtime.get('capabilities', []):
        if development_ram_receipt is None:
            raise ValueError('Verify this private candidate\'s real OS file boot in RAM before NAND installation')
        proof_path = _output(development_ram_receipt)
        if proof_path.is_symlink() or not 1 <= proof_path.stat().st_size <= 2 * 1024 * 1024:
            raise ValueError('Invalid development RAM execution receipt')
        proof_bytes = proof_path.read_bytes()
        proof = json.loads(proof_bytes)
        candidate_path = _output(proof.get('candidate_receipt', ''))
        if candidate_path.is_symlink() or not 1 <= candidate_path.stat().st_size <= 65536:
            raise ValueError('Invalid candidate RAM launch receipt')
        candidate = json.loads(candidate_path.read_text(encoding='utf-8'))
        execution = proof.get('execution', {})
        candidate_verified = (
            candidate.get('phase') == 'monitor-handshake-verified' and candidate.get('code_execution_verified') is True or
            candidate.get('phase') == 'ram-layout-entry-verified' and candidate.get('nand_layout_entry_verified') is True and
            candidate.get('execution', {}).get('code_sha256') == runtime['sha256'])
        if (proof.get('format') != 'linnet-n58-development-file-boot-v1' or
                proof.get('phase') != 'autonomous-file-os-execution-verified' or
                proof.get('native_build_id') != native['build_id'] or
                proof.get('payload_uploads_after_candidate_entry') != 0 or
                proof.get('durable_boot_state_verified') is not False or
                execution.get('build_id') != native['build_id'] or execution.get('first_frame') is not True or
                execution.get('readonly_code_bytes') != readonly or
                execution.get('readonly_code_sha256') != hashlib.sha256(native_code[:readonly]).hexdigest() or
                not candidate_verified or
                candidate.get('image_sha256') != stage['sha256'] or
                candidate.get('loader_build_id') != source['build_id'] or
                candidate.get('build_id') != runtime['build_id'] or
                candidate.get('persistent_writes') is not False):
            raise ValueError('Development execution evidence differs from this exact candidate/OS')
        development_proof = proof_bytes
    packed = _read(Path(stage_directory) / 'monitor.packed', stage['packed_bytes'], stage['packed_sha256'])
    _check_stage(payload,source,stage,image,packed,restore=restore)
    backup_root = _output(backup_directory)
    record_path = backup_root / 'plan.json'
    if record_path.is_symlink() or not 1 <= record_path.stat().st_size <= 131072:
        raise ValueError('Invalid Apple backup record')
    backup = json.loads(record_path.read_text(encoding='utf-8'))
    geometry = backup.get('geometry', {})
    if (backup.get('format') != 'linnet-n58-apple-backup-plan-v1' or
            backup.get('phase') != 'apple-backup-verified' or
            backup.get('target_id') != 'nano4g-n58s' or
            type(backup.get('bank')) is not int or not 1 <= backup['bank'] < 4 or
            geometry.get('page_bytes') != 4096 or geometry.get('pages_per_block') != 128 or
            geometry.get('id_prefix') not in payload.get('candidate_chip_families', []) or
            geometry.get('spare_bytes') not in (128, 218)):
        raise ValueError('Apple backup does not admit this boot transaction')
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    apple_image_path = backup_root / 'apple.img1'
    if apple_image_path.is_symlink() or not 1536 < apple_image_path.stat().st_size <= 0x25200:
        raise ValueError('Invalid saved Apple image bounds')
    apple_image = apple_image_path.read_bytes()
    authentication = authenticate(apple_image)
    if not authentication['apple_signature_verified'] or authentication['sha256'] != payload['apple_image_sha256']:
        raise ValueError('Saved Apple image does not authenticate')
    apple = encode_boot_block(apple_image, page_bytes=4096, spare_bytes=geometry['spare_bytes'], pages_per_block=128)
    if hashlib.sha256(apple).hexdigest() != backup['primary_block_sha256']:
        raise ValueError('Saved Apple physical block differs from its independent encoder')
    installed = encode_boot_block(image, page_bytes=4096, spare_bytes=geometry['spare_bytes'], pages_per_block=128)
    root = _output(output)
    root.mkdir(exist_ok=False)
    observed = inspect(directory, root / 'preflight')
    rows = {b['bank']: b for b in observed['banks']}
    selected = rows.get(backup['bank'])
    if (selected is None or selected['geometry']['id_prefix'] != geometry['id_prefix'] or
            selected['geometry']['spare_bytes'] != geometry['spare_bytes'] or
            selected['latest_context']['ways'] != 1 or
            not selected['latest_context']['block_zero_listed_in_pool'] or
            selected['latest_context']['block_zero_in_ring']):
        raise ValueError('Live secondary recovery layout differs from the saved backup')
    if _block(root / 'preflight', backup['bank'], geometry) != apple:
        raise ValueError('Live secondary copy differs from the complete authentic Apple block')
    primary = _block(root / 'preflight', 0, geometry)
    if not restore and primary != apple:
        raise ValueError('Installation requires the complete original Apple block on the primary bank')
    context = selected['latest_context']
    plan = dict(format='linnet-n58-boot-transaction-v1', phase='preflight-verified',
                operation='restore' if restore else 'install', target_id='nano4g-n58s',
                current_build_id=current['build_id'], maintenance_build_id=payload['build_id'],
                maintenance_sha256=payload['sha256'], first_stage_sha256=stage['sha256'],
                packed_sha256=stage['packed_sha256'], packed_bytes=stage['packed_bytes'],
                first_stage_monitor_build_id=source['build_id'],
                standalone_monitor_build_id=runtime['build_id'],
                bank=backup['bank'], context_row=context['block'] * 128 + context['page'],
                geometry=geometry, primary_before_sha256=hashlib.sha256(primary).hexdigest(),
                apple_block_sha256=hashlib.sha256(apple).hexdigest(),
                installed_block_sha256=hashlib.sha256(installed).hexdigest(),
                primary_write_attempted=False, primary_write_verified=False,
                standalone_boot_verified=False, completed_pages=[])
    if runtime['format'] == 'linnet-n58-sdram-monitor-v1':
        plan['standalone_runtime'] = runtime
    if 'native-readonly-development-boot' in runtime.get('capabilities', []):
        if native['kind'] != 'os' or native['build_id'] != runtime['development_image']['build_id']:
            raise ValueError('Standalone development runtime differs from its native OS build')
        plan.update(standalone_native_os_report=str(native_report_path),
                    standalone_native_os_build_id=native['build_id'],
                    standalone_source_directory=str(Path(source_directory).resolve()),
                    development_only=True, durable_boot_state_verified=False,
                    full_os_installation_complete=False)
    if source.get('embedded_apple') is not None:
        plan['standalone_apple_payload'] = source['embedded_apple']
    _write_fresh(root / 'apple-original.raw', apple)
    _write_fresh(root / 'linnet-candidate.raw', installed)
    _write_fresh(root / 'primary-before.raw', primary)
    _write_fresh(root / 'monitor.packed', packed)
    if development_proof is not None:
        _write_fresh(root / 'development-ram-proof.json', development_proof)
        plan.update(development_ram_proof_verified=True,
                    development_ram_proof_sha256=hashlib.sha256(development_proof).hexdigest())
    _save(root, plan)
    return root, plan, payload, packed, apple, installed


def prepare_initial_restore(directory, payload_directory, apple_image, root_record, output):
    """Back up a fresh initial CLOSED namespace for canonical Apple restoration.

    This role preserves every secondary prefix/Root byte. Namespace cleanup is
    a separate transaction, admitted only after primary restoration readback.
    OPEN, slots, a later Root or a different primary cannot enter this path.
    """
    current, _ = _runtime_artifacts(directory)
    payload, _ = _payload(payload_directory)
    binding = payload.get('closed_root_restore')
    if (payload.get('boot_prefix_restore') is not True or
            payload.get('guarded_primary_replacement') is not None or
            not isinstance(binding, dict) or binding.get('generation') != 1 or
            binding.get('ownership') != 'initial-closed-no-slots' or
            binding.get('namespace_cleanup') is not False or
            binding.get('guarded_replacement') is not None or
            not isinstance(binding.get('member_frame_sha256'), list) or
            len(binding['member_frame_sha256']) != 3):
        raise ValueError('A separate exact initial CLOSED restoration payload is required')
    root_bytes = _read(root_record, 4096, binding['root_sha256'])
    path = Path(apple_image)
    if path.is_symlink() or not 1536 < path.stat().st_size <= 0x25200:
        raise ValueError('Invalid original Apple image bounds')
    apple = path.read_bytes()
    auth = authenticate(apple)
    if (auth['apple_signature_verified'] is not True or
            auth['published_installer_hash_match'] is not True or
            auth['sha256'] != payload['apple_image_sha256'] or
            root_bytes[304:336].hex() != auth['sha256']):
        raise ValueError('Original Apple image differs from the native restoration binding')
    frames = []
    for member in range(3):
        frame = bytearray(b'\xff' * 1536)
        frame[:8] = b'LNN4JPG4'
        struct.pack_into('<4IQ', frame, 8, 4, 1536, member, 1024, 1)
        frame[32:64] = hashlib.sha256(root_bytes).digest()
        frame[64:1088] = root_bytes[:1024]
        struct.pack_into('<I', frame, 1532, zlib.crc32(frame[:1532]))
        if hashlib.sha256(frame).hexdigest() != binding['member_frame_sha256'][member]:
            raise ValueError('Initial CLOSED member frame differs from the native payload')
        frames.append(bytes(frame))
    root = _output(output)
    root.mkdir(exist_ok=False)
    observed = inspect(directory, root / 'preflight')
    banks = observed['banks']
    if [b['bank'] for b in banks] != [0, 1, 2, 3]:
        raise ValueError('Initial CLOSED restoration requires four identical NAND CEs')
    geometry = banks[0]['geometry']
    if (geometry['id_prefix'] not in payload.get('candidate_chip_families', []) or
            geometry['page_bytes'] != 4096 or geometry['pages_per_block'] != 128 or
            geometry['spare_bytes'] not in (128, 218) or
            any(b['chip_id'] != banks[0]['chip_id'] or b['geometry'] != geometry or
                b['independent_reads_match'] is not True or
                b['latest_context']['ways'] != 1 or
                not b['latest_context']['block_zero_listed_in_pool'] or
                b['latest_context']['block_zero_in_ring'] for b in banks)):
        raise ValueError('Fresh NAND/VSVFL ownership is outside the restoration scope')
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    before = [_block(root / 'preflight', bank, geometry) for bank in range(4)]
    canonical = encode_boot_block(apple, page_bytes=4096,
                                  spare_bytes=geometry['spare_bytes'], pages_per_block=128)
    image_rows = (len(apple) + 1535) // 1536
    for bank in (1, 2, 3):
        frame = frames[bank - 1]
        physical = b''.join(boot_ecc(frame[n:n + 512]) + frame[n:n + 512]
                            for n in range(0, 1536, 512)).ljust(stride, b'\xff')
        expected = (canonical[:image_rows * stride] + physical +
                    b'\xff' * ((127 - image_rows) * stride))
        if before[bank] != expected:
            raise ValueError('Secondary is not the exact initial CLOSED Apple prefix/member frame')
    logical = b''.join(before[0][row * stride + chunk * 538 + 26:
                                row * stride + chunk * 538 + 538]
                       for row in range(128) for chunk in range(3))
    length = 1536 + struct.unpack_from('<I', logical, 16)[0]
    if (logical[:8] != b'87202.0\x04' or not 1536 < length <= 1536 + 0x24c00 or
            hashlib.sha256(logical[:length]).digest() != root_bytes[336:368] or
            before[0] != encode_boot_block(logical[:length], page_bytes=4096,
                                           spare_bytes=geometry['spare_bytes'], pages_per_block=128)):
        raise ValueError('Primary differs from the exact Root-bound recovery bootstrap')
    hashes = [hashlib.sha256(data).hexdigest() for data in before]
    if any(hashes[b['bank']] != b['boot_block_sha256'] for b in banks):
        raise ValueError('Complete boot-block backups differ from the fresh capture')
    for bank, data in enumerate(before):
        _write_fresh(root / f'bank-{bank}-before.raw', data)
    _write_fresh(root / 'apple-original.raw', canonical)
    _write_fresh(root / 'authenticated-Apple.img1', apple)
    _write_fresh(root / 'initial-Root.bin', root_bytes)
    selected = banks[1]['latest_context']
    plan = dict(format='linnet-n58-initial-closed-restore-v1', phase='preflight-verified',
                operation='restore', target_id='nano4g-n58s', ordinary_installation=False,
                current_build_id=current['build_id'], maintenance_build_id=payload['build_id'],
                maintenance_sha256=payload['sha256'], root_sha256=binding['root_sha256'],
                bank=1, context_row=selected['block'] * 128 + selected['page'], geometry=geometry,
                before_sha256=hashes, primary_before_sha256=hashes[0],
                apple_block_sha256=hashlib.sha256(canonical).hexdigest(),
                primary_write_attempted=False, primary_write_verified=False,
                secondary_writes=False, media_writes=False, native_preview_verified=False,
                completed_pages=[])
    _save(root, plan)
    return root, plan


def prepare_guarded_initial(directory, payload_directory, stage_directory, source_directory,
                            previous_stage_directory, apple_image, root_record, output):
    """Prepare exact initial slot0 installation over the saved development loader.

    Every boot block and VFL selector is read afresh. The separately compiled
    maintenance owner binds this exact CLOSED proposal and previous primary;
    neither a later Root nor host physical addresses can widen that grant.
    No device mutation occurs until activate/apply after this full readback.
    """
    current,_=_runtime_artifacts(directory)
    payload,_=_payload(payload_directory)
    binding=payload.get('closed_root_restore',{})
    guarded=payload.get('guarded_primary_replacement',{})
    if (payload.get('boot_prefix_restore') is not True or
            binding.get('ownership')!='initial-closed-proposed-slot0' or
            binding.get('generation')!=1 or binding.get('namespace_cleanup') is not False or
            binding.get('guarded_replacement')!=guarded or
            guarded.get('exact_bound_image') is not True or
            not isinstance(binding.get('initial_os'),dict) or
            binding['initial_os'].get('confirmed') is not False or binding['initial_os'].get('slot')!=0):
        raise ValueError('Exact guarded initial slot0 maintenance is required')
    source,stage,image=_candidate_image(source_directory,stage_directory)
    packed=_read(Path(stage_directory)/'monitor.packed',stage['packed_bytes'],stage['packed_sha256'])
    _check_stage(payload,source,stage,image,packed)
    root_bytes=_read(root_record,4096,binding['root_sha256'])
    if (root_bytes[336:368].hex()!=stage['sha256'] or
            root_bytes[788:820].hex()!=stage['installation_binding']['installation_id']):
        raise ValueError('Initial Root does not name this exact bound bootstrap')
    apple_path=Path(apple_image)
    if apple_path.is_symlink() or not 1536<apple_path.stat().st_size<=0x25200:
        raise ValueError('Invalid authentic Apple image bounds')
    apple=apple_path.read_bytes();auth=authenticate(apple)
    if (auth['apple_signature_verified'] is not True or auth['published_installer_hash_match'] is not True or
            auth['sha256']!=payload['apple_image_sha256'] or root_bytes[304:336].hex()!=auth['sha256']):
        raise ValueError('Apple recovery image differs from the installation')
    if guarded.get('previous_role')=='authenticated-Apple-after-rollback':
        old=apple
        if (guarded.get('previous_image_sha256')!=auth['sha256'] or
                guarded.get('previous_logical_sha256')!=hashlib.sha256(apple.ljust(128*1536,b'\0')).hexdigest()):
            raise ValueError('Apple reinstallation predecessor differs from the authentic complete image')
    else:
        previous_path=Path(previous_stage_directory)
        previous_manifest=previous_path/'image.json'
        if previous_manifest.is_symlink() or not 1<=previous_manifest.stat().st_size<=65536:
            raise ValueError('Invalid guarded predecessor manifest bounds')
        previous=json.loads(previous_manifest.read_text(encoding='utf-8'))
        if (previous.get('format')!='linnet-n58-readonly-image-candidate-v1' or
                previous.get('target_id')!='nano4g-n58s' or previous.get('persistent_write_commands') is not False or
                previous.get('sha256')!=guarded.get('previous_image_sha256') or
                previous.get('boot_block_logical_sha256')!=guarded.get('previous_logical_sha256') or
                previous.get('bytes')!=stage['bytes']):
            raise ValueError('Previous primary differs from the exact guarded predecessor')
        old=_read(previous_path/'monitor.img1',previous['bytes'],previous['sha256'])
    frames=[]
    if not isinstance(binding.get('member_frame_sha256'),list) or len(binding['member_frame_sha256'])!=3:
        raise ValueError('Exact three-member initial Root binding is required')
    for member in range(3):
        frame=bytearray(b'\xff'*1536);frame[:8]=b'LNN4JPG4'
        struct.pack_into('<4IQ',frame,8,4,1536,member,1024,1)
        frame[32:64]=hashlib.sha256(root_bytes).digest();frame[64:1088]=root_bytes[:1024]
        struct.pack_into('<I',frame,1532,zlib.crc32(frame[:1532]))
        if hashlib.sha256(frame).hexdigest()!=binding['member_frame_sha256'][member]:
            raise ValueError('Initial Root member differs from the frozen maintenance image')
        frames.append(bytes(frame))
    root=_output(output);root.mkdir(exist_ok=False)
    observed=inspect(directory,root/'preflight');banks=observed['banks']
    if [b['bank'] for b in banks]!=[0,1,2,3]:
        raise ValueError('Guarded initial installation requires all four NAND CEs')
    geometry=banks[0]['geometry']
    if (geometry['id_prefix'] not in payload.get('candidate_chip_families',[]) or
            geometry['page_bytes']!=4096 or geometry['pages_per_block']!=128 or
            geometry['spare_bytes'] not in (128,218) or
            any(b['chip_id']!=banks[0]['chip_id'] or b['geometry']!=geometry or
                b['independent_reads_match'] is not True or b['latest_context']['ways']!=1 or
                not b['latest_context']['block_zero_listed_in_pool'] or
                b['latest_context']['block_zero_in_ring'] for b in banks)):
        raise ValueError('Fresh NAND ownership differs from the guarded initial scope')
    stride=4096+geometry['spare_bytes']
    before=[_block(root/'preflight',bank,geometry) for bank in range(4)]
    canonical=encode_boot_block(apple,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)
    expected_old=encode_boot_block(old,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)
    candidate=encode_boot_block(image,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)
    if before[0]!=expected_old:
        raise ValueError('Preserve the different current primary; no initial replacement was admitted')
    rows=(len(apple)+1535)//1536
    for bank in (1,2,3):
        frame=frames[bank-1]
        physical=b''.join(boot_ecc(frame[n:n+512])+frame[n:n+512] for n in range(0,1536,512)).ljust(stride,b'\xff')
        expected=canonical[:rows*stride]+physical+b'\xff'*((127-rows)*stride)
        if before[bank]!=expected:
            raise ValueError('Secondary differs from its complete initial Apple prefix and exact Root member')
    hashes=[hashlib.sha256(data).hexdigest() for data in before]
    if any(hashes[b['bank']]!=b['boot_block_sha256'] for b in banks):
        raise ValueError('Complete physical backups differ from the independent live capture')
    for bank,data in enumerate(before):_write_fresh(root/f'bank-{bank}-before.raw',data)
    for name,data in (('apple-original.raw',canonical),('linnet-candidate.raw',candidate),
                      ('primary-before.raw',before[0]),('monitor.packed',packed),('initial-Root.bin',root_bytes)):
        _write_fresh(root/name,data)
    contexts=[b['latest_context']['block']*128+b['latest_context']['page'] for b in banks]
    plan=dict(format='linnet-n58-guarded-initial-install-v1',phase='preflight-verified',operation='install',
        target_id='nano4g-n58s',ordinary_installation=False,native_initial_candidate=True,
        current_build_id=current['build_id'],maintenance_build_id=payload['build_id'],maintenance_sha256=payload['sha256'],
        first_stage_sha256=stage['sha256'],packed_sha256=stage['packed_sha256'],packed_bytes=stage['packed_bytes'],
        first_stage_monitor_build_id=source['build_id'],standalone_monitor_build_id=source['embedded_runtime']['build_id'],
        bank=1,context_row=contexts[1],guarded_context_rows=contexts,geometry=geometry,before_sha256=hashes,
        root_sha256=binding['root_sha256'],installation_id=stage['installation_binding']['installation_id'],
        initial_os=binding['initial_os'],primary_before_sha256=hashes[0],apple_block_sha256=hashlib.sha256(canonical).hexdigest(),
        installed_block_sha256=hashlib.sha256(candidate).hexdigest(),primary_write_attempted=False,primary_write_verified=False,
        standalone_boot_verified=False,completed_pages=[])
    _save(root,plan);return root,plan


def preview_initial_restore(root, plan):
    """Verify every native projected page before enabling the one-shot start."""
    if (plan.get('format') != 'linnet-n58-initial-closed-restore-v1' or
            plan.get('operation') != 'restore' or plan.get('phase') != 'prepared-in-ram' or
            plan.get('primary_write_attempted') or plan.get('native_preview_verified')):
        raise ValueError('A fresh admitted initial CLOSED restoration is required')
    stride = plan['geometry']['page_bytes'] + plan['geometry']['spare_bytes']
    expected = _read(Path(root) / 'apple-original.raw', stride * 128, plan['apple_block_sha256'])
    projected = bytearray()
    device, identity = connect(plan['maintenance_build_id'])
    with device:
        for page in range(128):
            if _result(device, 0xc2, value=page) != 1:
                raise RuntimeError('Native original Apple page preview refused')
            raw = b''.join(device.control(0xc0, 0x56, value=n, length=64)
                           for n in range(0, 4352, 64))[:stride]
            if raw != expected[page * stride:(page + 1) * stride]:
                raise ValueError('Native restoration preview differs from the canonical Apple block')
            projected.extend(raw)
        native = _status(device)
        if (native['status'], native['state'], native['next_page'], native['last_page'],
                native['hardware_status']) != (1, 0, 0, 0xffffffff, 0):
            raise ValueError('Restoration preview changed native transaction progress')
    _write_fresh(Path(root) / 'native-Apple-preview.raw', projected)
    plan.update(native_preview_verified=True, preview_identity=identity,
                native_preview_sha256=hashlib.sha256(projected).hexdigest())
    _save(root, plan)
    return plan


def activate(root, plan, payload_directory):
    payload, code = _payload(payload_directory)
    if payload['build_id'] != plan['maintenance_build_id'] or payload['sha256'] != plan['maintenance_sha256']:
        raise ValueError('Maintenance payload differs from the transaction record')
    plan['identity'] = _load_monitor(plan['current_build_id'], payload, code)
    device, _ = connect(payload['build_id'])
    with device:
        row = plan['context_row']
        result = _result(device, 0x67, value=row & 0xffff, index=plan['bank'] | ((row >> 16) << 2))
        if result != 1:
            raise RuntimeError(f'Native Apple recovery-source admission failed: status {result}')
        if plan.get('format')=='linnet-n58-guarded-initial-install-v1':
            rows=plan.get('guarded_context_rows')
            if not isinstance(rows,list) or len(rows)!=4:
                raise ValueError('Fresh four-bank guarded VFL selectors are required')
            for bank,row in enumerate(rows):
                if type(row) is not int or not 128<=row<0x100000:
                    raise ValueError('Invalid guarded VFL selector')
                if _result(device,0xc6,value=row&0xffff,index=bank|((row>>16)<<2))!=1:
                    raise RuntimeError('Native guarded VFL admission refused bank '+str(bank))
            # Recheck the complete physical preimages in the same executing
            # maintenance lifetime before its native final barrier and erase.
            stride=plan['geometry']['page_bytes']+plan['geometry']['spare_bytes']
            for bank in range(4):
                before=_read(root/f'bank-{bank}-before.raw',stride*128,plan['before_sha256'][bank])
                _verify_live_block(device,bank,before,stride)
            plan['guarded_native_preflight_verified']=True
        if plan['operation'] == 'install':
            packed = _read(root / 'monitor.packed', plan['packed_bytes'], plan['packed_sha256'])
            upload(device, packed)
            if _result(device, 0x66) != 1:
                raise RuntimeError('Native packed/expanded image verification failed')
    plan.update(phase='prepared-in-ram', native_recovery_source_verified=True,
                native_image_verified=plan['operation'] == 'install')
    _save(root, plan)


def _steps(device, root, plan, expected, *, restoring):
    stride = plan['geometry']['page_bytes'] + plan['geometry']['spare_bytes']
    for page in range(128):
        result = _result(device, 0x69, value=page)
        native = _status(device)
        page_hash = hashlib.sha256(expected[page * stride:(page + 1) * stride]).hexdigest()
        if (result != 1 or native['status'] != 1 or native['next_page'] != page + 1 or
                native['last_page'] != page or native['page_sha256'] != page_hash):
            plan['native_status'] = native
            raise RuntimeError(f'Primary page {page} failed verification: status {result}')
        plan['completed_pages'].append(dict(page=page, physical_sha256=page_hash))
        _save(root, plan)
        if page % 16 == 15:
            print(f'Primary {"Apple restore" if restoring else "Linnet image"}: {page + 1}/128 pages verified', flush=True)
    if _status(device)['state'] != (4 if restoring else 3):
        raise RuntimeError('Native complete logical boot-block verification failed')
    def verify(bank, wanted):
        try:
            _verify_live_block(device, bank, wanted, stride)
        except PhysicalReadbackMismatch as error:
            prefix = f'{"restore" if restoring else "install"}-mismatch-bank-{bank}-page-{error.page}'
            captures = {}
            for name, data in (('expected', error.expected), ('first', error.first), ('second', error.second)):
                filename = prefix + '-' + name + '.raw'
                _write_fresh(root / filename, data)
                captures[name] = dict(file=filename, bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            plan.setdefault('physical_readback_mismatches', []).append(dict(
                restoring=restoring, bank=bank, page=error.page, captures=captures))
            _save(root, plan)
            raise
    verify(0, expected)
    if plan.get('format') in ('linnet-n58-initial-closed-restore-v1','linnet-n58-guarded-initial-install-v1'):
        for bank in (1, 2, 3):
            original = _read(root / f'bank-{bank}-before.raw', stride * 128, plan['before_sha256'][bank])
            verify(bank, original)
    else:
        original = _read(root / 'apple-original.raw', stride * 128, plan['apple_block_sha256'])
        verify(plan['bank'], original)


def _begin_once(device, identity, sessions, root, plan, *, restoring):
    """Send one erase/start, recovering only a proved same-live completion.

    A Windows timeout is not a NAND failure. Never replay the destructive
    request. Reattach with the same code, port and unchanged USB generation,
    then require the native completed-erase state and retained exact stage.
    Cold restart, an intervening USB reset or ambiguous progress requires fresh
    recovery admission; none may become an automatic rollback erase.
    """
    try:
        rows=interfaces(pids=(0x1225,))
        if len(rows)!=1:raise RuntimeError('Expected one maintenance interface before primary start')
        location=_location(rows[0]['path'])
    except Exception:
        # No start was sent. A selection/query failure must not cause the
        # caller's generic failure path to erase a still-healthy primary.
        plan.update(native_begin_uncertain=True,native_begin_preflight_failed=True)
        _save(root,plan)
        raise
    try:
        answer=_result(device,0x6b if restoring else 0x68)
        plan['native_begin_uncertain']=False
        return device,answer
    except OSError as error:
        if getattr(error,'winerror',None)!=121:
            plan['native_begin_uncertain']=True
            _save(root,plan)
            raise
        device.close()
        plan.update(native_begin_uncertain=True,begin_transport_timeout=dict(
            winerror=121,command=0x6b if restoring else 0x68,request_repeated=False,
            before_identity=identity,usb_location=location))
        _save(root,plan)
    deadline=time.monotonic()+40;last=None
    while time.monotonic()<deadline:
        candidate=None
        try:
            rows=interfaces(pids=(0x1225,))
            if len(rows)!=1 or _location(rows[0]['path'])!=location:
                raise RuntimeError('Maintenance USB location changed during transaction recovery')
            candidate,current=connect(plan['maintenance_build_id'])
            if (current['usb_resets']!=identity['usb_resets'] or
                    current['requests']<=identity['requests']):
                raise ValueError('Maintenance generation changed; fresh recovery admission is required')
            native=_status(candidate)
            expected_state=2 if restoring else 1
            completed=(native['status']==1 and native['state']==expected_state and
                       native['next_page']==0 and native['last_page']==0xffffffff and
                       native['hardware_status']==1)
            refused=(native['state']==0 and native['next_page']==0 and
                     native['status'] in (64,66,68,90,91))
            if not completed and not refused:
                raise ValueError('Native progress is ambiguous; erase/start must not be repeated')
            if completed and not restoring and _result(candidate,0x66)!=1:
                raise ValueError('The exact staged image did not survive the timeout')
            plan.update(native_begin_uncertain=False,begin_transport_recovered=dict(
                identity=current,native_status=native,request_repeated=False,
                retained_exact_stage=completed and not restoring))
            _save(root,plan)
            sessions.enter_context(candidate)
            return candidate,native['status']
        except (OSError,RuntimeError) as error:
            last=error
            if candidate is not None:candidate.close()
            time.sleep(.2)
        except Exception:
            if candidate is not None:candidate.close()
            raise
    raise TimeoutError(f'Could not prove the same live native transaction after timeout: {last}')


def apply(root, plan):
    if plan.get('phase') != 'prepared-in-ram' or plan.get('primary_write_verified'):
        raise ValueError('A fresh prepared transaction is required before primary replacement')
    if plan.get('format')=='linnet-n58-guarded-initial-install-v1' and (
            plan.get('guarded_native_preflight_verified') is not True or
            plan.get('native_initial_candidate') is not True or plan.get('ordinary_installation') is not False):
        raise ValueError('Exact same-live guarded initial preflight is required')
    if plan.get('development_only') and plan['operation'] == 'install':
        if plan.get('development_ram_proof_verified') is not True:
            raise ValueError('Private development NAND entry requires its exact prior RAM execution proof')
        proof = Path(root) / 'development-ram-proof.json'
        if proof.is_symlink() or hashlib.sha256(proof.read_bytes()).hexdigest() != plan.get('development_ram_proof_sha256'):
            raise ValueError('Private development RAM execution proof changed')
    stride = plan['geometry']['page_bytes'] + plan['geometry']['spare_bytes']
    apple = _read(root / 'apple-original.raw', stride * 128, plan['apple_block_sha256'])
    restoring = plan['operation'] == 'restore'
    installed = None if restoring else _read(root / 'linnet-candidate.raw', stride * 128, plan['installed_block_sha256'])
    try:
        device, identity = connect(plan['maintenance_build_id'])
        with ExitStack() as sessions:
            sessions.enter_context(device)
            if plan.get('format') == 'linnet-n58-initial-closed-restore-v1':
                if (not restoring or plan.get('native_preview_verified') is not True or
                        identity['usb_resets'] != plan['preview_identity']['usb_resets'] or
                        identity['requests'] <= plan['preview_identity']['requests']):
                    raise ValueError('Same-live initial CLOSED native preview is required before restoration')
                _read(root / 'native-Apple-preview.raw', stride * 128, plan['apple_block_sha256'])
                for bank in range(4):
                    before = _read(root / f'bank-{bank}-before.raw', stride * 128, plan['before_sha256'][bank])
                    _verify_live_block(device, bank, before, stride)
            plan.update(phase='erasing-primary', primary_write_attempted=True)
            _save(root, plan)
            device,status = _begin_once(device,identity,sessions,root,plan,restoring=restoring)
            if status != 1:
                plan['native_status'] = _status(device)
                if status in (64, 66, 68, 90, 91):
                    plan['primary_write_attempted'] = False
                raise RuntimeError(f'Primary transaction start failed: status {status}')
            plan['phase'] = 'restoring-apple' if restoring else 'writing-first-stage'
            _save(root, plan)
            _steps(device, root, plan, apple if restoring else installed, restoring=restoring)
        plan.update(phase='apple-restored-verified' if restoring else 'first-stage-installed-verified',
                    primary_write_verified=True, secondary_copy_unchanged=True)
        return plan
    except Exception as error:
        plan.update(phase='failed', error_type=type(error).__name__, error=str(error))
        _save(root, plan)
        if not restoring and plan.get('primary_write_attempted') and not plan.get('native_begin_uncertain'):
            try:
                device, identity = connect(plan['maintenance_build_id'])
                with ExitStack() as sessions:
                    sessions.enter_context(device)
                    device,status = _begin_once(device,identity,sessions,root,plan,restoring=True)
                    if status != 1:
                        raise RuntimeError(f'Rollback admission/erase failed: status {status}')
                    plan.update(phase='rolling-back-apple', completed_pages=[])
                    _save(root, plan)
                    _steps(device, root, plan, apple, restoring=True)
                plan.update(phase='installation-failed-apple-restored', rollback_verified=True,
                            secondary_copy_unchanged=True)
            except Exception as rollback_error:
                plan.update(phase='recovery-required', rollback_error=str(rollback_error))
        raise
    finally:
        _save(root, plan)


def restart_guarded_initial(root,plan,port,*,progress=lambda message:None):
    """One installed reset followed by exact Root-derived native OS confirmation."""
    from tools.link.campaign import wait_ready
    if (plan.get('format')!='linnet-n58-guarded-initial-install-v1' or
            plan.get('phase')!='first-stage-installed-verified' or
            plan.get('primary_write_verified') is not True or
            plan.get('guarded_native_preflight_verified') is not True or
            plan.get('ordinary_installation') is not False or
            not isinstance(port,str) or not port.startswith('apple:')):
        raise ValueError('A verified exact initial primary transaction is required')
    rows=interfaces(pids=(0x1225,))
    if len(rows)!=1 or _location(rows[0]['path'])!=_location(port):
        raise ValueError('The selected Nano USB location changed before initial restart')
    stride=plan['geometry']['page_bytes']+plan['geometry']['spare_bytes']
    expected=_read(root/'linnet-candidate.raw',stride*128,plan['installed_block_sha256'])
    device,identity=connect(plan['maintenance_build_id'])
    with device:
        _verify_live_block(device,0,expected,stride)
        for bank in (1,2,3):
            before=_read(root/f'bank-{bank}-before.raw',stride*128,plan['before_sha256'][bank])
            _verify_live_block(device,bank,before,stride)
        plan.update(phase='initial-restart-attempted',before_restart_identity=identity,
              ram_uploads_after_restart=0,automatic_restart_replay=False,
              startup_usb_location=_location(rows[0]['path']))
        _save(root,plan)
        progress('Starting the installed native Nano image and confirming storage...')
        try:
            device.control(0x40,0x53,value=0x4c4e)
        except OSError as error:
            plan.update(phase='initial-restart-ack-uncertain',restart_error=str(error));_save(root,plan)
    return observe_guarded_initial_startup(root,plan,port,progress=progress)


def _initial_startup_port(location):
    """Resolve native Link at the pinned physical port after USB re-enumeration."""
    from tools.link.nano4_link import NativeTransport
    matches=[]
    for endpoint in NativeTransport.discover():
        try:current=_location(endpoint['path'])
        except (OSError,RuntimeError,ValueError):continue
        if current==location:matches.append(endpoint['port'])
    if len(matches)>1:raise ValueError('Multiple native Nano endpoints occupy the selected USB location')
    return matches[0] if matches else None


def observe_guarded_initial_startup(root,plan,port,*,progress=lambda message:None,timeout_seconds=1800,cancelled=lambda:False,usb_location=None):
    """Observe a previously submitted installed reset; never repeat it.

    Initial recovery can perform separate full original-state audits before R
    and its first BASE. Keep each Link wait bounded while preserving that work.
    """
    from tools.link.campaign import wait_ready
    if (plan.get('format')!='linnet-n58-guarded-initial-install-v1' or
            plan.get('phase') not in ('initial-restart-attempted','initial-restart-ack-uncertain',
                'native-initial-startup-needs-inspection','native-initial-startup-still-observing','native-initial-startup-observing') or
            plan.get('primary_write_verified') is not True or plan.get('guarded_native_preflight_verified') is not True or
            plan.get('automatic_restart_replay') is not False or plan.get('ram_uploads_after_restart')!=0 or
            type(timeout_seconds) is not int or not 1<=timeout_seconds<=3600 or
            not isinstance(port,str) or not port.startswith('apple:')):
        raise ValueError('Exact verified initial reset evidence is required for startup observation')
    if 'error' in plan:plan.setdefault('startup_previous_errors',[]).append(plan.pop('error'))
    location=usb_location if usb_location is not None else plan.get('startup_usb_location')
    if location is None:location=_location(port)
    if (not isinstance(location,list) or not location or
            any(not isinstance(value,str) or not value for value in location) or
            len(set(location))!=len(location)):
        raise ValueError('Initial startup requires the saved physical Nano USB location')
    location=sorted(value.upper() for value in location)
    if plan.get('startup_usb_location',location)!=location:
        raise ValueError('Initial startup USB location differs from its saved reset')
    plan['startup_usb_location']=location
    plan['phase']='native-initial-startup-observing';_save(root,plan)
    startup_message=None
    def observation(snapshot):
        nonlocal startup_message
        plan['startup_last_observation']=snapshot;_save(root,plan)
        recovery=snapshot.get('native_recovery')
        if recovery and (recovery.get('error') or recovery.get('unsafe')):
            reason=('storage error '+str(recovery['error']) if recovery.get('error') else 'an unsafe storage state')
            raise RuntimeError('The Nano stopped before Linnet could start ('+reason+'). '
                'Installation is incomplete. Keep USB connected. The full diagnostics have been saved.')
        message='Checking the installed Nano and waiting for OS readiness...'
        storage=recovery or snapshot.get('native_storage')
        if storage:
            message={
                1:'Discovering the installed Nano storage...',
                2:'Verifying the installed startup and Apple recovery copies...',
                3:'Reading the native storage context...',
                4:'Recovering the native storage journal...',
                5:'Auditing the initial native storage pool...',
                6:'Auditing the Apple storage before its first native mount...',
                7:'Checking the verified storage before Linnet startup...',
                9:'Preparing the initial native storage baseline...',
                10:'Checking the initial native journal capacity...',
                11:'Checking the initial native DATA space...',
                12:'Creating the initial native storage lease...',
                13:'Independently verifying the initial native storage lease...',
                14:'Checking the verified initial storage lease...',
                30:'Checking the filesystem before opening native storage...',
                31:'Verifying the installed files before opening native storage...',
                33:'Capturing the verified native storage map...',
                34:'Opening and independently verifying the native storage namespace...',
                35:'Activating the verified native storage pool...',
                36:'Preparing the native storage write lease...',
                37:'Checking native storage and media-library readiness...',
                38:'Preparing native journal space...',
                39:'Preparing native DATA space...',
                43:'Verifying the installed system files...',
                45:'Reading and verifying the installed Linnet image...',
                46:'Recording the verified Linnet startup attempt...',
                47:'Verifying the installed recovery image...',
                48:'Confirming persistent Linnet startup...',
            }.get(storage.get('phase'),'Preparing the installed Nano for Linnet startup...')
        if message!=startup_message:
            startup_message=message;progress(message)
    deadline=time.monotonic()+timeout_seconds
    try:
        image=plan['initial_os']
        expected=dict(target_id='nano4g-n58s',profile='release',build_id=image['build_id'],sha256=image['sha256'])
        while True:
            remaining=deadline-time.monotonic()
            if remaining<=0:raise TimeoutError('Initial native startup observation reached its bounded deadline')
            if cancelled():raise RuntimeError('Startup observation stopped; inspect its saved transaction before continuing')
            selected_port=_initial_startup_port(location)
            if selected_port is None:
                if plan.get('startup_usb_present') is not False:
                    plan['startup_usb_present']=False;_save(root,plan)
                    progress('Waiting for the installed Nano at its selected USB port...')
                time.sleep(min(.5,remaining));continue
            if plan.get('startup_live_port')!=selected_port:
                plan.setdefault('startup_ports',[]).append(dict(port=selected_port,usb_location=location))
                plan.update(startup_live_port=selected_port,startup_usb_present=True);_save(root,plan)
            try:
                # BootROM's serial-bearing instance differs from native Link.
                # Re-discover between short read-only windows so Recovery/OS
                # transitions never pin the observer to a vanished instance.
                ready=wait_ready(port=selected_port,expected=expected,generation=2,library=True,timeout=min(10,remaining),progress=observation,cancelled=cancelled)
                break
            except TimeoutError as error:
                plan.setdefault('startup_waits',[]).append(str(error))
                plan['phase']='native-initial-startup-still-observing';_save(root,plan)
                if time.monotonic()>=deadline:raise
                progress(startup_message or 'Continuing installed native startup observation without another reset...')
        native=ready.get('native_storage',{})
        if (native.get('installation_id')!=plan['installation_id'] or
                native.get('state')!=1 or not native.get('startup_confirmed') or
                not native.get('native_write_candidate_ready') or native.get('confirmed_slot')!=0 or
                native.get('attempt_pending') or native.get('boot_generation')!=3 or native.get('root_masks')!=0x707):
            raise RuntimeError('Initial Nano startup is missing exact persistent Root confirmation')
        plan.update(phase='native-initial-startup-verified',standalone_boot_verified=True,
            native_startup=ready,full_os_installation_complete=False)
        _save(root,plan);return plan
    except Exception as error:
        plan.update(phase='native-initial-startup-needs-inspection',error=str(error));_save(root,plan);raise


def observe_boot(root, plan):
    if plan['phase'] != 'first-stage-installed-verified':
        raise ValueError('A verified first-stage installation is required before restart')
    native_image = None
    if plan.get('standalone_native_os_report'):
        from tools.link.nano4_native_os import _image
        native_image = _image(plan['standalone_native_os_report'])
        if native_image[0]['build_id'] != plan['standalone_native_os_build_id']:
            raise ValueError('The standalone native OS artifact changed')
    rows = interfaces(pids=(0x1225,))
    if len(rows) != 1:
        raise RuntimeError('Expected one Nano maintenance monitor before restart')
    location = _location(rows[0]['path'])
    device, identity = connect(plan['maintenance_build_id'])
    plan['before_restart_identity'] = identity
    with device:
        device.control(0x40, 0x53, value=0x4c4e)
    plan.update(phase='waiting-for-standalone-boot', ram_uploads_after_restart=0)
    _save(root, plan)
    if native_image:
        from tools.link.nano4_native_os import observe
        report, code, readonly = native_image
        def progress(update):
            plan['native_observation'] = update
            _save(root, plan)
        try:
            execution = observe(report, code, readonly, progress, wait_seconds=300, expected_location=location)
            plan.update(phase='standalone-native-os-verified', standalone_boot_verified=True,
                        standalone_native_execution=execution)
            return plan
        except Exception as error:
            plan.update(phase='standalone-native-os-not-observed', native_observation_error=str(error))
            raise
        finally:
            _save(root, plan)
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        try:
            rows = interfaces(pids=(0x1225,))
            if len(rows) != 1 or _location(rows[0]['path']) != location:
                time.sleep(.25)
                continue
            device, identity = connect(plan['standalone_monitor_build_id'])
            with device:
                execution = None
                if plan.get('standalone_runtime'):
                    from tools.link.nano4_memory import verify_runtime_execution
                    execution = verify_runtime_execution(device, plan['standalone_runtime'])
        except (OSError, RuntimeError):
            time.sleep(.25)
            continue
        plan.update(phase='standalone-monitor-verified', standalone_boot_verified=True,
                    standalone_identity=identity, standalone_execution=execution)
        _save(root, plan)
        return plan
    plan.update(phase='standalone-boot-not-observed')
    _save(root, plan)
    raise TimeoutError('Standalone monitor was not observed after the restart request')


def prepare_apple_boot(root, plan):
    """Return the native OS to SRAM while Hold is still unlocked.

    Lock Hold only after this completes. The first stage deliberately selects
    Apple before touching SDRAM when Hold is locked; an A5 return with Hold
    already locked would therefore be a RAM Apple handoff, not a reset proof.
    """
    if plan.get('phase') != 'standalone-native-os-verified' or not plan.get('standalone_boot_verified'):
        raise ValueError('Verify standalone native OS execution before preparing Apple selection')
    from tools.link.nano4_native_os import return_to_monitor
    _boot_artifacts(plan['standalone_source_directory'])
    source, _ = _runtime_artifacts(plan['standalone_source_directory'])
    if source['build_id'] != plan['first_stage_monitor_build_id']:
        raise ValueError('The standalone SRAM recovery artifact changed')
    from tools.link.apple_dfu import AppleDFU
    rows = interfaces(pids=(0x1225,))
    if len(rows) != 1:raise RuntimeError('Expected one native OS before SRAM recovery')
    with AppleDFU(rows[0]['path'], pids=(0x1225,)) as device:
        if device.control(0xc0,0xa0,length=64)[8:40].hex() != plan['standalone_native_os_build_id']:
            raise ValueError('The running native OS build changed')
        hold = struct.unpack_from('<I',device.control(0xc0,0xa1,length=64),60)[0]
        if hold:raise ValueError('Unlock Hold before returning the native OS to SRAM')
    plan['before_apple_native_return'] = return_to_monitor(
        Path(plan['standalone_source_directory']),Path(plan['standalone_native_os_report']),
        Path(root) / 'native-return-before-apple.json')
    plan['phase'] = 'standalone-sram-ready-for-apple-check'
    _save(root,plan)
    return plan


def observe_apple_boot(root, plan, *, wait_seconds=120):
    """Reset a verified NAND runtime into its Hold-selected Apple path.

    No payload is uploaded after reset. Keep the preceding runtime proof and
    the Apple observation separate; a physical screen check remains external.
    """
    if type(wait_seconds) is not int or not 1 <= wait_seconds <= 180:
        raise ValueError('Apple USB wait must be between one and 180 seconds')
    native = plan.get('phase') == 'standalone-sram-ready-for-apple-check'
    if plan.get('phase') not in ('standalone-monitor-verified','standalone-sram-ready-for-apple-check') or not plan.get('standalone_boot_verified'):
        raise ValueError('Verify the exact standalone runtime before checking NAND Apple selection')
    apple = plan.get('standalone_apple_payload')
    runtime = plan.get('standalone_runtime')
    if not isinstance(apple, dict) or not isinstance(runtime, dict):
        raise ValueError('Standalone Apple selection requires validated embedded payload records')
    if len(bytes.fromhex(apple.get('build_id', ''))) != 32:
        raise ValueError('Invalid embedded Apple build identity')
    expected_build = plan['standalone_monitor_build_id']
    if native:
        _boot_artifacts(plan['standalone_source_directory'])
        runtime, _ = _runtime_artifacts(plan['standalone_source_directory'])
        if runtime['build_id'] != plan['first_stage_monitor_build_id']:
            raise ValueError('The standalone SRAM recovery artifact changed')
        expected_build = runtime['build_id']
    rows = interfaces(pids=(0x1225,))
    if len(rows) != 1:
        raise RuntimeError('Expected one standalone Nano runtime before reset')
    location = _location(rows[0]['path'])
    device, identity = connect(expected_build)
    with device:
        _hardware_idle(device, runtime)
        plan.update(phase='waiting-for-standalone-apple',
                    before_apple_restart_identity=identity,
                    apple_selection_ram_uploads_after_restart=0,
                    standalone_hold_apple_verified=False,
                    apple_usb_detected=False, apple_interface_confirmed=False)
        _save(root, plan)
        device.control(0x40, 0x53, value=0x4c4e)
    try:
        from tools.link.nano4_recovery import _observe_apple
        _observe_apple(apple, location, plan, wait_seconds=wait_seconds)
        plan.update(phase='standalone-apple-usb-verified', standalone_hold_apple_verified=True)
        return plan
    except Exception as error:
        plan.update(phase='standalone-apple-not-observed',
                    apple_observation_error_type=type(error).__name__, apple_observation_error=str(error))
        raise
    finally:
        _save(root, plan)


def observe_apple_restore(root, plan, *, wait_seconds=120):
    if type(wait_seconds) is not int or not 1 <= wait_seconds <= 180:
        raise ValueError('Apple USB wait must be between one and 180 seconds')
    if plan['phase'] != 'apple-restored-verified':
        raise ValueError('A verified Apple restoration is required before restart')
    rows = interfaces(pids=(0x1225,))
    if len(rows) != 1:
        raise RuntimeError('Expected one Nano maintenance monitor before restart')
    location = _location(rows[0]['path'])
    device, identity = connect(plan['maintenance_build_id'])
    plan['before_restart_identity'] = identity
    with device:
        device.control(0x40, 0x53, value=0x4c4e)
    plan.update(phase='waiting-for-restored-apple', ram_uploads_after_restart=0,
                apple_usb_detected=False, apple_interface_confirmed=False,
                apple_usb_wait_limit_seconds=wait_seconds, apple_usb_observation_attempts=0)
    _save(root, plan)
    started = time.monotonic()
    deadline = started + wait_seconds
    while time.monotonic() < deadline:
        time.sleep(.5)
        plan['apple_usb_observation_attempts'] += 1
        rows = _query("ConvertTo-Json -Compress -InputObject @("
            "Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "
            "'USB\\VID_05AC&PID_1263\\*' } | ForEach-Object { "
            "[pscustomobject]@{Status=$_.Status;Locations=@((Get-PnpDeviceProperty "
            "-InstanceId $_.InstanceId -KeyName DEVPKEY_Device_LocationPaths).Data)} })")
        plan['apple_usb_wait_seconds'] = round(time.monotonic() - started, 3)
        if any(row.get('Status') == 'OK' and
               sorted(n.upper() for n in row.get('Locations', [])) == location for row in rows):
            plan.update(phase='restored-apple-usb-verified', apple_usb_detected=True)
            _save(root, plan)
            return plan
    plan.update(phase='restored-apple-boot-not-observed')
    _save(root, plan)
    raise TimeoutError(f'Restored Apple USB was not observed within {wait_seconds} seconds after restart')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--payload-directory', type=Path, required=True)
    parser.add_argument('--stage-directory', type=Path, required=True)
    parser.add_argument('--stage-monitor-directory', type=Path,
                        help='Source loader bundle when different from the running monitor')
    parser.add_argument('--development-ram-receipt', type=Path,
                        help='Exact private candidate real OS file-boot proof, required before development NAND install')
    parser.add_argument('--backup-directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--plan-only', action='store_true')
    mode.add_argument('--prepare-only', action='store_true')
    mode.add_argument('--install', action='store_true')
    mode.add_argument('--restore', action='store_true')
    parser.add_argument('--restart', action='store_true')
    args = parser.parse_args()
    if args.restart and not (args.install or args.restore):
        parser.error('--restart requires --install or --restore')
    root, plan, _, _, _, _ = prepare(args.directory, args.payload_directory, args.stage_directory,
                                     args.backup_directory, args.output, restore=args.restore,
                                     stage_monitor_directory=args.stage_monitor_directory,
                                     development_ram_receipt=args.development_ram_receipt)
    if not args.plan_only:
        activate(root, plan, args.payload_directory)
    if args.install or args.restore:
        apply(root, plan)
        if args.restart:
            (observe_apple_restore if args.restore else observe_boot)(root, plan)
    print(json.dumps({key: plan[key] for key in ('phase', 'primary_write_attempted',
                                                'primary_write_verified', 'standalone_boot_verified')}, indent=2))
