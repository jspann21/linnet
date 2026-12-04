"""Retire a discarded native namespace after canonical Apple restoration.

The read-only audit accepts complete pristine records, never mounts the old
volume, and supplies no write admission. The separate native owner rechecks
Apple, geometry, context, records and all exact preimages before each erase.
"""
import copy
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import struct
import zlib

from tools.link.nano4_image import boot_ecc, encode_boot_block
from tools.link.nano4_apple_image import authenticate
from tools.link.nano4_boot_backup import _block

FORMAT = 'linnet-n58-restored-Apple-cleanup-v1'
UNBOUND = b'LNN4RAC1' + struct.pack('<2I', 1, 256) + bytes(236) + bytes(4)
UNBOUND = UNBOUND[:252] + struct.pack('<I', zlib.crc32(UNBOUND[:252]))


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _identity(data):
    return len(data) == 32 and data not in (bytes(32), b'\xff' * 32)


def _logical(raw):
    data = b''.join(raw[n*538+26:n*538+538] for n in range(3))
    encoded = b''.join(boot_ecc(data[n:n+512])+data[n:n+512] for n in range(0,1536,512))
    if raw != encoded.ljust(len(raw), b'\xff'):
        raise ValueError('Retirement requires pristine complete physical pages; preserve corrected or unknown data')
    return data


def _frame(data, member):
    if (len(data) != 1536 or struct.unpack_from('<I',data,12)[0] != 1536 or
            struct.unpack_from('<I',data,16)[0] != member or
            struct.unpack_from('<I',data,1532)[0] != zlib.crc32(data[:1532])):
        raise ValueError('Unknown, torn or wrong-member native record; preserve the block')
    if data[:8] == b'LNN4JPG4':
        root = data[64:1088] + b'\xff'*3072
        semantic = hashlib.sha256(b'LNN4SEM4'+root[20:28]+root[32:368]+root[400:720]+
            root[724:740]+root[788:820]+root[852:1004]+root[1004:1016]).digest()
        if (struct.unpack_from('<I',data,8)[0] != 4 or struct.unpack_from('<I',data,20)[0] != 1024 or
                data[1088:1532] != b'\xff'*444 or data[32:64] != hashlib.sha256(root).digest() or
                root[:8] != b'LNN4JRT4' or struct.unpack_from('<2I',root,8) != (4,1024) or
                data[24:32] != root[16:20]+root[720:724] or not int.from_bytes(data[24:32],'little') or
                root[1004:1008] != b'OWN1' or struct.unpack_from('<I',root,1008)[0] not in (1,2,3,4) or
                struct.unpack_from('<I',root,1012)[0] not in (512,4096) or root[1016:1020] != b'\xff'*4 or
                struct.unpack_from('<I',root,1020)[0] != zlib.crc32(root[:1020]) or root[820:852] != semantic):
            raise ValueError('Native Root integrity or ownership differs; preserve the block')
        return root[788:820], int.from_bytes(data[24:32],'little'), data[32:64]
    if data[:8] not in (b'LNN4RMF1',b'LNN4CTF1',b'LNN4DPF1') or struct.unpack_from('<I',data,8)[0] != 1:
        raise ValueError('Unrecognized secondary record; preserve the block')
    index,parts,length = struct.unpack_from('<3I',data,20)
    if (not all(_identity(data[n:n+32]) for n in (32,64,96)) or not 0 <= index < parts or
            parts != (length+1403)//1404 or
            (data[:8] == b'LNN4RMF1' and (not 144 <= length <= 12420 or (length-132)%12)) or
            (data[:8] == b'LNN4CTF1' and length != 4096) or
            (data[:8] == b'LNN4DPF1' and not 516 <= length <= 56160) or
            data[128+min(1404,length-index*1404):1532] != b'\xff'*(1404-min(1404,length-index*1404))):
        raise ValueError('Invalid native fragment envelope; preserve the block')
    return data[64:96], None, None


def audit(directory, *, expected_installation_id=None):
    """Classify a saved double-read capture; never accesses the Nano."""
    directory = Path(directory)
    observed = json.loads((directory/'manifest.json').read_text(encoding='utf-8'))
    banks = observed['banks']
    geometry = banks[0]['geometry']
    if ([b['bank'] for b in banks] != [0,1,2,3] or geometry['page_bytes'] != 4096 or
            geometry['pages_per_block'] != 128 or geometry['spare_bytes'] not in (128,218) or
            any(b['geometry'] != geometry or b['chip_id'] != banks[0]['chip_id'] or
                b['independent_reads_match'] is not True or b['latest_context']['ways'] != 1 or
                not b['latest_context']['block_zero_listed_in_pool'] or b['latest_context']['block_zero_in_ring']
                for b in banks)):
        raise ValueError('Saved NAND identity, read agreement or block-zero ownership is outside retirement scope')
    stride = 4096+geometry['spare_bytes']
    blocks = [_block(directory,n,geometry) for n in range(4)]
    if any(len(data) != stride*128 or _sha(data) != bank['boot_block_sha256'] for bank,data in zip(banks,blocks)):
        raise ValueError('Saved complete blocks differ from their inspection hashes')
    logical = b''.join(_logical(blocks[0][n*stride:(n+1)*stride]) for n in range(128))
    length = 1536+struct.unpack_from('<I',logical,16)[0]
    if logical[:8] != b'87202.0\x03' or not 1536 < length <= 1536+0x24c00:
        raise ValueError('Canonical Apple primary is required before native retirement')
    image = logical[:length];auth = authenticate(image)
    if (not auth['apple_signature_verified'] or not auth['published_installer_hash_match'] or
            blocks[0] != encode_boot_block(image,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)):
        raise ValueError('Complete primary is not the authenticated canonical Apple block')
    rows = (length+1535)//1536
    identities = set();members = [];generations = {}
    for bank in (1,2,3):
        data = blocks[bank]
        if data == b'\xff'*len(data):
            members.append(dict(bank=bank,classification='erased',roots=0));continue
        if data[:rows*stride] != blocks[0][:rows*stride]:
            raise ValueError('A secondary Apple prefix differs; preserve all blocks')
        roots = 0
        for row in range(rows,128):
            raw = data[row*stride:(row+1)*stride]
            if raw == b'\xff'*stride:continue
            identity,generation,digest = _frame(_logical(raw),bank-1)
            identities.add(identity)
            if generation is not None:
                roots += 1
                if generation in generations and generations[generation] != digest:
                    raise ValueError('Conflicting native Root generation; preserve all blocks')
                generations[generation] = digest
        if not roots:raise ValueError('No complete native Root identifies this secondary; preserve it')
        members.append(dict(bank=bank,classification='restored-Apple-native-records',roots=roots))
    if len(identities) != 1 or not _identity(next(iter(identities))):
        raise ValueError('Retirement requires one unambiguous discarded installation')
    installation = next(iter(identities)).hex()
    if expected_installation_id is not None and installation != expected_installation_id:
        raise ValueError('Discarded namespace differs from the selected installation')
    return dict(format='linnet-n58-restored-Apple-audit-v1',installation_id=installation,
        geometry=geometry,chip_id=banks[0]['chip_id'],apple_image_sha256=auth['sha256'],
        apple_image_rows=rows,primary_canonical=True,persistent_writes=False,
        context_rows=[b['latest_context']['block']*128+b['latest_context']['page'] for b in banks],
        before_sha256=[_sha(data) for data in blocks],members=members,
        root_generations=sorted(generations))


def template_report(code):
    if code.count(UNBOUND) != 1:raise ValueError('Expected one unique retirement parameter object')
    offset = code.index(UNBOUND)
    return dict(format='linnet-n58-restored-Apple-template-v1',parameter_offset=offset,
        bytes=len(code),sha256=_sha(code),code_sha256=_sha(code[:offset]+bytes(256)+code[offset+256:]))


def validate_template(report,code):
    if (report.get('format') != FORMAT or report.get('target_id') != 'nano4g-n58s' or
            report.get('entry_address') != 0x22000050 or report.get('bytes') != len(code) or
            report.get('sha256') != _sha(code) or not 32 <= len(code) <= 0xffb0 or
            report.get('primary_bank_writes') is not False or report.get('media_writes') is not False or
            report.get('persistent_write_commands') is not True or report.get('cleanup_status_abi') != 3 or
            report.get('ordinary_installation') is not False or report.get('boot_source_preflight') is not True or
            report.get('canonical_Apple_primary_required') is not True or
            report.get('all_three_native_preflights_required') is not True or report.get('physical_block') != 0 or
            report.get('target_scope') != 'exact-bound-restored-Apple-native-secondary-records' or
            report.get('restored_cleanup_template') != template_report(code)):
        raise ValueError('Invalid isolated restored Apple retirement template')
    return report['restored_cleanup_template']


def bind(report,code,evidence):
    """Replace one data object; instructions and all other bytes stay pinned."""
    template = validate_template(report,code)
    if (evidence.get('format') != 'linnet-n58-restored-Apple-audit-v1' or
            evidence.get('primary_canonical') is not True or report.get('apple_image_sha256') != evidence['apple_image_sha256']):
        raise ValueError('Fresh authenticated restored Apple evidence is required')
    p = bytearray(UNBOUND)
    struct.pack_into('<2I4I',p,16,int.from_bytes(bytes.fromhex(evidence['chip_id'])[:4],'little'),
        evidence['geometry']['page_bytes']+evidence['geometry']['spare_bytes'],*evidence['context_rows'])
    p[40:72] = bytes.fromhex(evidence['installation_id'])
    p[72:200] = b''.join(bytes.fromhex(h) for h in evidence['before_sha256'])
    if len(p) != 256:raise ValueError('Retirement data exceeds its fixed object')
    struct.pack_into('<I',p,252,zlib.crc32(p[:252]))
    at = template['parameter_offset'];bound = code[:at]+bytes(p)+code[at+256:]
    if _sha(bound[:at]+bytes(256)+bound[at+256:]) != template['code_sha256']:
        raise ValueError('Retirement binding changed executable bytes')
    selected = copy.deepcopy(report)
    selected.update(sha256=_sha(bound),restored_cleanup_binding=dict(template_sha256=_sha(code),
        code_sha256=template['code_sha256'],parameters_sha256=_sha(p),evidence_sha256=_sha(json.dumps(evidence,sort_keys=True).encode())))
    return selected,bound


def cleanup(inspector_directory,template_directory,capture_directory,output,*,progress=lambda message:None):
    """Fresh one-shot retirement; ambiguous operations cannot be resumed here."""
    from contextlib import ExitStack
    from tools.link import nano4_initial_cleanup as protocol
    from tools.link.nano4_boot_backup import _load_monitor,_verify_live_block
    from tools.link.nano4_dfu import _read
    from tools.link.nano4_boot_install import _write_fresh
    from tools.link.nano4_monitor import _artifacts,_output,connect,hello
    from tools.studio.installer import _save
    inspector,inspection_code = _artifacts(inspector_directory)
    template_directory = Path(template_directory)
    report = json.loads((template_directory/'monitor.json').read_text(encoding='utf-8'))
    code = _read(template_directory/'monitor.bin',report['bytes'],report['sha256'])
    validate_template(report,code)
    evidence = audit(capture_directory)
    payload,bound = bind(report,code,evidence)
    root = _output(output);root.mkdir(exist_ok=False)
    plan = dict(format='linnet-n58-restored-Apple-cleanup-transaction-v1',phase='prepared',
        target_id='nano4g-n58s',current_build_id=inspector['build_id'],
        maintenance_build_id=payload['build_id'],maintenance_sha256=payload['sha256'],
        evidence=evidence,completed_banks=[],operations=[],persistent_write_attempted=False,
        persistent_writes=False,primary_bank_writes=False,media_writes=False,automatic_mutation_replay=False)
    def save():
        plan['updated_at'] = datetime.now(timezone.utc).isoformat()
        _save(root/'cleanup.json',plan,durable=True)
    expected = [_block(Path(capture_directory),bank,evidence['geometry']) for bank in range(4)]
    if [_sha(data) for data in expected] != evidence['before_sha256']:
        raise ValueError('Retirement capture changed after classification')
    for bank,data in enumerate(expected):_write_fresh(root/f'bank-{bank}-before.raw',data)
    _write_fresh(root/'monitor.bin',bound)
    _save(root/'monitor.json',payload,replace=False)
    save()
    stride = 4096+evidence['geometry']['spare_bytes'];blank = b'\xff'*(stride*128)
    status = lambda device:protocol._status(device,magic=b'LNN4CLR3')
    try:
        plan.update(phase='loading-maintenance',identity=_load_monitor(inspector['build_id'],payload,bound));save()
        device,identity = connect(payload['build_id'])
        with ExitStack() as sessions:
            sessions.enter_context(device)
            for bank in (3,2,1):
                if expected[bank] == blank:continue
                for member in [n for n in (1,2,3) if n != bank]+[bank]:
                    progress(f'Checking restored Apple storage: member {member}, retirement target {bank}')
                    digest = protocol._preflight(device,member,evidence['context_rows'][member],stride,
                        progress=lambda sample:progress(
                            f'Checking restored Apple storage: member {member}, retirement target {bank}, '
                            f'page {sample["page"]} of 128'))
                    if digest != _sha(expected[member]):raise ValueError('Native preimage differs from the durable retirement backup')
                device = protocol._begin_once(device,identity,sessions,root,plan,bank,digest,status_reader=status)
                expected[bank] = blank
                for member in range(4):_verify_live_block(device,member,expected[member],stride)
                _write_fresh(root/f'bank-{bank}-after.raw',blank)
                plan.update(phase='secondary-blank-verified',completed_banks=[n for n in (3,2,1) if expected[n] == blank],
                    persistent_writes=True,all_four_sha256=[_sha(data) for data in expected]);save()
                identity = hello(device,payload['build_id'])
            for member in range(4):_verify_live_block(device,member,expected[member],stride)
        plan.update(phase='restored-Apple-namespace-retired',primary_unchanged=True,all_secondary_blocks_blank=True);save()
        plan['inspection_return'] = _load_monitor(payload['build_id'],inspector,inspection_code)
        plan['readonly_monitor_restored'] = True
        return plan
    except Exception as error:
        plan.update(phase='recovery-required',error_type=type(error).__name__,error=str(error));raise
    finally:save()
