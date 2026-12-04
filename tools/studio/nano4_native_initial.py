"""Portable native Nano initial artifacts and data-only installation binding.

The package is checked offline. Installation binds it to a fresh random identity.
"""
import copy
import hashlib
import io
import json
from pathlib import Path
import stat
import struct
import tempfile
import zipfile
import zlib

from tools.studio import nano4_initial_parameters as parameters
from tools.studio import nano4_prebuilt as prebuilt
from tools.studio.nano4_binding import bind_first_stage
from tools.studio.nano4_recovery_package import _read
from tools.studio import nano4_ram_entry as ram_entry

FORMAT = 'linnet-n58-private-native-initial-v6'
PREPARATION_ROLES = ('inspect', 'initialize', 'commission')
COMMISSION_FILES=frozenset({'preparation/commission.LOS','preparation/commission.json'})
COMMISSION_ABI=b'LNN4ICM1'+struct.pack('<2I',1,24)+b'LNN4CEND'
RETIREMENT_FILES = frozenset({'maintenance/restored/monitor.bin','maintenance/restored/monitor.json'})
BUNDLED_INSTALL=Path('resources/nano4g-n58s/install.zip')
BACKUP_FILES=frozenset({'maintenance/backup/monitor.bin','maintenance/backup/monitor.json'})
MAINTENANCE_FILES=frozenset({'maintenance/prefix/monitor.bin','maintenance/prefix/monitor.json',
    'maintenance/initial/monitor.bin','maintenance/initial/monitor.json',
    'maintenance/initial/template.json','maintenance/initial/prototype-root.bin'})
PREVIOUS_FILES=frozenset({'previous/image.json','previous/monitor.img1','previous/monitor.packed'})
MAX_BYTES = 16 * 1024 * 1024
FILES = frozenset({
    'loader/monitor.bin', 'loader/monitor.json',
    'loader/runtime/monitor.bin', 'loader/runtime/monitor.json',
    'loader/apple/monitor.bin', 'loader/apple/monitor.json',
    'loader/recovery/RECOVERY.LOS', 'loader/recovery/image.json',
    'stage/monitor.img1', 'stage/monitor.packed', 'stage/image.json',
    'os/OS0.LOS', 'os/image.json', 'apple/boot.img1',
    'preparation/inspect.LOS', 'preparation/inspect.json',
    'preparation/initialize.LOS', 'preparation/initialize.json',
    'preparation/execution.json', 'inspection/monitor.bin', 'inspection/monitor.json',
    'inspection/monitor.dfu',
    'ram-entry/entry.bin', 'ram-entry/entry.json',
}) | PREVIOUS_FILES | MAINTENANCE_FILES | BACKUP_FILES | RETIREMENT_FILES | COMMISSION_FILES
BOUND_FILES = FILES | {'preparation/inspect-entry.bin', 'preparation/initialize-entry.bin', 'preparation/commission-entry.bin'}
KEYS = frozenset({'format', 'target_id', 'development_only', 'hardware_qualified',
    'ordinary_installation', 'installation_authorized', 'device_admitted', 'files'})
_TEMPLATE_ID = bytes.fromhex('12' * 32)
_PROBE_ID = hashlib.sha256(b'Linnet uninstalled native package consistency check').digest()


def require_stock_install():
    from tools.studio.targets import TARGETS
    blocker = TARGETS['nano4g-n58s'].get('stock_install_blocker')
    if blocker:
        raise ValueError(blocker)


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def commissioning_abi(image):
    """Read the immutable role marker; this never supplies native admission."""
    if not isinstance(image,bytes) or not 128<=len(image)<=0x400000:
        raise ValueError('Select a bounded native preparation image')
    count=0;offset=0
    while (offset:=image.find(COMMISSION_ABI[:8],offset))!=-1:
        record=image[offset:offset+24]
        if record[8:12]==struct.pack('<I',1) or record[16:24]==COMMISSION_ABI[16:]:
            if record!=COMMISSION_ABI:raise ValueError('Invalid immutable native commissioning ABI')
            count+=1
        offset+=8
    if count>1:raise ValueError('Ambiguous immutable native commissioning ABI')
    return bool(count)


def _inventory(files, *, bound=False):
    if (type(bound) is not bool or not isinstance(files, dict) or set(files) != (BOUND_FILES if bound else FILES) or
            any(not isinstance(data, bytes) or not 1 <= len(data) <=
                (65536 if name.endswith('.json') else 0x400000)
                for name, data in files.items()) or sum(map(len, files.values())) > MAX_BYTES):
        raise ValueError('Invalid native initial package inventory or bounds')
    return {name: dict(bytes=len(data), sha256=_sha(data)) for name, data in sorted(files.items())}


def _bound(files, reports, installation_id):
    return bind_first_stage(reports['loader/monitor.json'], files['loader/monitor.bin'],
        reports['stage/image.json'], files['stage/monitor.img1'],
        files['stage/monitor.packed'], installation_id)


def _validate_public_reports(reports):
    """Packaged provenance can reference archive members and the synthetic template ID."""
    private_fields = {'ecid', 'deviceid', 'chipids', 'factorysha256', 'historicalmergesha256',
                      'hardwareid', 'volumeuuid', 'diskguid', 'devicepath', 'hostpath'}
    for report in reports.values():
        pending = [report]
        while pending:
            value = pending.pop()
            if isinstance(value, dict):
                for key, item in value.items():
                    field = ''.join(ch for ch in key.casefold() if ch.isalnum())
                    if (field in private_fields or 'serial' in field or
                            field.endswith(('uniqueid', 'instanceid'))):
                        raise ValueError('Nano stock package metadata contains a device identifier')
                    if field.endswith('installationid') and item != _TEMPLATE_ID.hex():
                        raise ValueError('Nano stock package contains a bound installation identifier')
                    pending.extend((key, item))
            elif isinstance(value, list):
                pending.extend(value)
            elif isinstance(value, str) and value not in FILES:
                drive_path = len(value) >= 2 and value[0].isalpha() and value[1] == ':'
                if drive_path or '/' in value or '\\' in value:
                    raise ValueError('Nano stock package metadata references a path outside the package')


def _validate_public_prototype(reports, root):
    # Only these bytes describe the source device. File digests, boot fields and
    # the checksum are checked by the existing maintenance template reader.
    # Actual installation uses its separately verified, newly published Root.
    hardware_fields = ((32, 136), (432, 720), (756, 788), (852, 884))
    if (len(root) != 4096 or any(any(root[start:end]) for start, end in hardware_fields) or
            root[788:820] != _TEMPLATE_ID or root[1012:1016] != struct.pack('<I', 512)):
        raise ValueError('Nano stock package needs a neutral maintenance Root prototype')
    previous = reports['previous/image.json'].get('installation_binding')
    if (not isinstance(previous, dict) or previous.get('installation_id') != _TEMPLATE_ID.hex() or
            reports['maintenance/initial/template.json'].get('prototype_installation_id') != _TEMPLATE_ID.hex()):
        raise ValueError('Nano stock package needs the public template installation identifier')


def validate(manifest, files):
    """Check all members and their cross-bindings; no stored path is followed."""
    inventory = _inventory(files)
    if (not isinstance(manifest, dict) or set(manifest) != KEYS or
            manifest.get('format') != FORMAT or manifest.get('target_id') != 'nano4g-n58s' or
            manifest.get('development_only') is not True or
            any(manifest.get(name) is not False for name in
                ('hardware_qualified', 'ordinary_installation', 'installation_authorized', 'device_admitted')) or
            manifest['files'] != inventory):
        raise ValueError('Native initial package policy or exact inventory differs')
    from tools.studio.nano4_initial_quarantine import require_portable_image
    for name, data in files.items():
        if not name.endswith('.json'):
            require_portable_image(data)
    reports = {name: prebuilt._json(data) for name, data in files.items() if name.endswith('.json')}
    _validate_public_prototype(reports, files['maintenance/initial/prototype-root.bin'])
    _validate_public_reports(reports)
    previous=reports['previous/image.json']
    from tools.studio.nano4_binding import canonicalize_first_stage
    canonicalize_first_stage(previous,files['previous/monitor.img1'],files['previous/monitor.packed'])
    if (previous.get('format')!='linnet-n58-readonly-image-candidate-v1' or
            previous.get('target_id')!='nano4g-n58s' or previous.get('development_only') is not True or
            previous.get('persistent_write_commands') is not False or
            previous.get('bytes')!=0x600+0x1c000+128+702 or
            len(files['previous/monitor.img1'])!=previous['bytes'] or
            _sha(files['previous/monitor.img1'])!=previous.get('sha256') or
            _sha(files['previous/monitor.img1'].ljust(128*1536,b'\0'))!=previous.get('boot_block_logical_sha256') or
            _sha(files['previous/monitor.img1'][:64])!='af7f2dcb547bc2b23021023c706a2b092cd5736e34bf7f867fe323fb2af98f65'):
        raise ValueError('Invalid installation template reference image')

    # Existing artifact readers consume the archive's fixed child paths.
    from tools.link.nano4_monitor import _boot_artifacts, _artifacts
    with tempfile.TemporaryDirectory(prefix='linnet-n58-native-initial-') as temporary:
        root = Path(temporary)
        for name, data in files.items():
            if not name.startswith(('loader/', 'inspection/')):
                continue
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        runtime, _ = _boot_artifacts(root / 'loader')
        inspection, _ = _artifacts(root / 'inspection')
    if not {'verified-sdram-entry', 'verified-sdram-staging', 'read-sdram',
            'ram-apple-handoff-payload', 'read-nand-raw-row'} <= set(inspection.get('capabilities', [])):
        raise ValueError('Native initial inspection monitor lacks required read-only and RAM operations')
    from tools.link.nano4_dfu import CONTAINER_SHA256, ENTRY
    dfu = files['inspection/monitor.dfu']
    source = files['inspection/monitor.bin']
    original = bytearray(dfu)
    if (len(dfu) != 131072 or dfu[0x50:0x50+len(source)] != source or
            struct.unpack_from('<I', dfu, 0x1fffa)[0] != ENTRY):
        raise ValueError('Prebuilt inspection DFU differs from its selected SRAM monitor')
    original[0x50:0x50+len(source)] = bytes(len(source))
    original[0x1fffa:0x1fffe] = b'RDDA'
    if _sha(original) != CONTAINER_SHA256:
        raise ValueError('Inspection DFU container differs from the pinned published input')
    ram_entry.validate(reports['ram-entry/entry.json'], files['ram-entry/entry.bin'], files['inspection/monitor.bin'])
    if runtime.get('guarded_recovery_runtime') is not True:
        raise ValueError('Native initial package needs the guarded Root-before-FAT loader')
    bound = _bound(files, reports, _PROBE_ID)
    stage = reports['stage/image.json']
    image = files['stage/monitor.img1']
    entry = stage.get('entry_bytes')
    if (type(entry) is not int or not 32 <= entry <= 1024 or
            image.find(files['loader/monitor.bin']) != 0xc00 + entry or
            image[0x600:0xc00] != bytes.fromhex('0000a0e1') * 384 or
            image[0x40:0x50] != bytes.fromhex('9711b59214344bf231cf20fb2bfaf6a9') or
            any(image[0x50:0x600])):
        raise ValueError('Invalid native first-stage entry geometry')
    from tools.link.nano4_recovery_installation import inspect as installation_info, validate_image
    loader = reports['loader/monitor.json']
    at = loader['installation']['offset_in_monitor']
    descriptor = bound['loader'][at:at+256]
    installation = installation_info(descriptor)
    validate_image(descriptor, files['loader/recovery/RECOVERY.LOS'])
    recovery = reports['loader/recovery/image.json']
    if (recovery.get('native_write_candidate') is not True or
            recovery.get('native_boot_candidate') is not True):
        raise ValueError('Initial native boot needs the exact standalone recovery role')
    from tools.link.nano4_apple_image import authenticate
    apple = authenticate(files['apple/boot.img1'])
    if (not apple['published_installer_hash_match'] or
            apple['sha256'] != installation['apple_sha256']):
        raise ValueError('Original Apple recovery image differs from INS2')
    from tools.studio.nano4_native_update import _validate as validate_os
    os_info, pair = validate_os(reports['os/image.json'], files['os/OS0.LOS'])
    if pair['fallback_sha256'] != installation['recovery_sha256']:
        raise ValueError('Initial OS requires a different immutable Recovery loader')
    from tools.studio.nano4_initial_quarantine import admission_mode
    required_mode=admission_mode(files['loader/recovery/RECOVERY.LOS'])
    if admission_mode(files['os/OS0.LOS'],paired=True)!=required_mode:
        raise ValueError('Initial OS and immutable Recovery admission modes differ')
    execution = reports['preparation/execution.json']
    roles=PREPARATION_ROLES
    if not isinstance(execution, dict) or set(execution) != set(roles):
        raise ValueError('Expected the exact native preparation execution roles')
    for role in roles:
        metadata = execution[role]
        image_data = files['preparation/'+role+'.LOS']
        if admission_mode(image_data)!=required_mode:
            raise ValueError('Native preparation and immutable Recovery admission modes differ')
        if commissioning_abi(image_data)!=(role=='commission'):
            raise ValueError('Native preparation commissioning role differs from its immutable ABI')
        if (not isinstance(metadata, dict) or set(metadata) != {'kind', 'target_id', 'build_id',
                'instruction_cache_policy', 'native_usb_protocol', 'readonly_code_bytes', 'readonly_code_sha256'} or
                metadata.get('kind') != 'os' or metadata.get('target_id') != 'nano4g-n58s' or
                metadata.get('build_id') != reports['preparation/'+role+'.json'].get('build_id') or
                metadata.get('instruction_cache_policy') != 'owned-identity-mmu-dcache' or
                type(metadata.get('native_usb_protocol')) is not int or
                metadata['native_usb_protocol'] not in ((31,32) if role=='inspect' else (33,) if role=='commission' else (31,)) or
                type(metadata.get('readonly_code_bytes')) is not int or
                not 64 <= metadata['readonly_code_bytes'] <= len(image_data)-128 or
                _sha(image_data[128:128+metadata['readonly_code_bytes']]) != metadata['readonly_code_sha256']):
            raise ValueError('Native preparation execution identity or code extent differs')
        record = parameters.validate_template(reports['preparation/'+role+'.json'],
            image_data)
        selected = installation_info(bytes.fromhex(record['installation']))
        if (any(selected[name] != installation[name] for name in
                ('recovery_build', 'recovery_sha256', 'apple_sha256', 'recovery_bytes', 'entry_address')) or
                record['apple_bytes'] != len(files['apple/boot.img1']) or
                record['desired_bytes'] != len(image) or
                record['initial_os'] != dict(bytes=len(files['os/OS0.LOS']), sha256=os_info['sha256'])):
            raise ValueError('Native preparation template changes recovery, Apple or OS identities')
    if (len({reports['preparation/'+role+'.json']['build_id'] for role in roles})!=len(roles) or
            len({files['preparation/'+role+'.LOS'] for role in roles})!=len(roles)):
        raise ValueError('Native preparation roles must have distinct compiled identities')
    from tools.studio import nano4_initial_maintenance as maintenance
    maintenance.validate(reports['maintenance/initial/template.json'],reports['maintenance/initial/monitor.json'],
        files['maintenance/initial/monitor.bin'],files,files['maintenance/initial/prototype-root.bin'])
    from tools.link.nano4_prefix import _payload as prefix_payload
    with tempfile.TemporaryDirectory(prefix='linnet-n58-prefix-validation-') as temporary:
        directory=Path(temporary)
        for name in ('monitor.bin','monitor.json'):(directory/name).write_bytes(files['maintenance/prefix/'+name])
        prefix,_=prefix_payload(directory)
    if prefix.get('apple_image_sha256')!=installation['apple_sha256']:
        raise ValueError('Secondary prefix maintenance changes the preserved Apple identity')
    from tools.link.nano4_boot_backup import _maintenance
    with tempfile.TemporaryDirectory(prefix='linnet-n58-stock-backup-') as temporary:
        directory=Path(temporary)
        for name in ('monitor.bin','monitor.json'):(directory/name).write_bytes(files['maintenance/backup/'+name])
        backup,_=_maintenance(directory)
    if backup.get('apple_image_sha256')!=installation['apple_sha256']:
        raise ValueError('Stock backup role changes the preserved Apple identity')
    from tools.link.nano4_restored_cleanup import validate_template
    role=reports['maintenance/restored/monitor.json']
    validate_template(role,files['maintenance/restored/monitor.bin'])
    if role['apple_image_sha256']!=installation['apple_sha256']:
        raise ValueError('Restored Apple retirement changes the preserved Apple identity')
    return dict(reports=reports, installation=installation, os=os_info,
        development_only=True, ordinary_installation=False, device_admitted=False)


def load(path, *, expected_sha256=None):
    """Read a strict bounded ZIP, without extraction or build dependencies."""
    raw = _read(path, MAX_BYTES)
    digest = _sha(raw)
    if expected_sha256 is not None and expected_sha256 != digest:
        raise ValueError('Selected native initial package changed')
    try:
        with zipfile.ZipFile(io.BytesIO(raw)) as archive:
            entries = archive.infolist()
            if (len(entries) != len(FILES)+1 or
                    {entry.filename for entry in entries} != FILES|{'manifest.json'} or
                    sum(entry.file_size for entry in entries) > MAX_BYTES):
                raise ValueError('Native initial package has extra, missing or duplicate paths')
            for entry in entries:
                mode = stat.S_IFMT(entry.external_attr >> 16)
                if (entry.is_dir() or entry.flag_bits & 1 or mode not in (0, stat.S_IFREG) or
                        entry.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) or
                        not 1 <= entry.file_size <=
                        (65536 if entry.filename.endswith('.json') else 0x400000)):
                    raise ValueError('Invalid native initial ZIP member type or extent')
            manifest = prebuilt._json(archive.read('manifest.json'))
            if manifest.get('format') != FORMAT:
                raise ValueError('Select the complete stock Nano installation package')
            files = {name: archive.read(name) for name in FILES}
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError, EOFError, zlib.error) as error:
        raise ValueError('Unreadable native initial ZIP') from error
    identity = validate(manifest, files)
    return dict(manifest=manifest, files=files, identity=identity, sha256=digest)


def bind(package, installation_id):
    """Bind the stock installation package to a random installation identity."""
    identity = validate(package['manifest'], package['files'])
    original = package['files']
    reports = identity['reports']
    result = _bound(original, reports, installation_id)
    files = dict(original)
    files.update({'loader/monitor.bin': result['loader'],
        'loader/monitor.json': prebuilt._dump(result['loader_report']),
        'stage/monitor.img1': result['image'], 'stage/monitor.packed': result['packed'],
        'stage/image.json': prebuilt._dump(result['image_report'])})
    at = result['loader_report']['installation']['offset_in_monitor']
    descriptor = result['loader'][at:at+256]
    current=files['apple/boot.img1']
    for role in PREPARATION_ROLES:
        report_name = 'preparation/'+role+'.json'
        image_name = 'preparation/'+role+'.LOS'
        record = copy.deepcopy(parameters.validate_template(reports[report_name], original[image_name]))
        record.update(current_bytes=len(current),
            current_sha256=_sha(current), desired_bytes=len(result['image']),
            desired_sha256=_sha(result['image']), installation=descriptor.hex())
        report, image = parameters.bind_preparation(reports[report_name], original[image_name], record)
        parameters.validate_bound(reports[report_name], original[image_name], report, image)
        files[report_name] = prebuilt._dump(report)
        files[image_name] = image
        files['preparation/'+role+'-entry.bin'] = ram_entry.bind(reports['ram-entry/entry.json'],
            original['ram-entry/entry.bin'], original['inspection/monitor.bin'], image[128:])
    # Recheck the actual embedded children after binding and every INS2/image
    # relationship, not only the installation ID or saved inventory.
    from tools.link.nano4_recovery_installation import validate_image
    validate_image(descriptor, files['loader/recovery/RECOVERY.LOS'])
    return dict(files=files, installation_id=installation_id.hex(),
        descriptor_sha256=_sha(descriptor), template_sha256=package['sha256'],
        development_only=True, ordinary_installation=False, device_admitted=False,
        device_writes_started=False, apple_predecessor=True)


def create(loader, stage, os_report, apple_image, inspection_report, initialization_report,
           inspection_monitor, admission_entry, dfu_container, output, *, previous_stage, initial_maintenance, prefix_maintenance, stock_backup, restored_cleanup, commission_report):
    """Developer packaging only; consumption and binding need no compiler."""
    from tools.studio.targets import ROOT
    from tools.inspect.image import pack
    from tools.link.nano4_native_os import _image
    from tools.studio.nano4_native_update import FORMAT as OS_FORMAT
    files = {}
    for name in FILES:
        if name.startswith('loader/'):
            files[name] = _read(Path(loader)/name.removeprefix('loader/'), 0x400000)
        elif name.startswith('stage/'):
            files[name] = _read(Path(stage)/name.removeprefix('stage/'), 0x400000)
    source = json.loads(_read(os_report, 8*1024*1024))
    if (source.get('native_storage_candidate') is not True or source.get('native_link_candidate') is not True or
            source.get('bringup_only') is not True or source.get('kind') != 'os'):
        raise ValueError('Initial OS must be an explicit native storage build')
    data = _read(ROOT/source['artifacts']['los'], 0x400000)
    files['os/OS0.LOS'] = data
    files['os/image.json'] = prebuilt._dump(dict(format=OS_FORMAT, target_id='nano4g-n58s',
        development_only=True, hardware_qualified=False, ordinary_installation=False,
        bytes=len(data), build_id=source['build_id'], sha256=source['native_link_image_sha256'], profile=source['profile']))
    files['apple/boot.img1'] = _read(apple_image, 0x25200)
    for name in ('monitor.bin', 'monitor.json'):
        files['inspection/'+name] = _read(Path(inspection_monitor)/name, 65536)
    from tools.link.nano4_dfu import CONTAINER_SHA256, ENTRY
    container = bytearray(_read(dfu_container, 131072))
    if _sha(container) != CONTAINER_SHA256:
        raise ValueError('Select the pinned published inspection container')
    code = files['inspection/monitor.bin']
    container[0x50:0x50+len(code)] = code
    struct.pack_into('<I', container, 0x1fffa, ENTRY)
    files['inspection/monitor.dfu'] = bytes(container)
    for name in ('entry.bin', 'entry.json'):
        files['ram-entry/'+name] = _read(Path(admission_entry)/name, 65536)
    execution = {}
    roles=[('inspect',inspection_report,False),('initialize',initialization_report,True)]
    roles.append(('commission',commission_report,False))
    for role, source_path, write in roles:
        source, payload, extent = _image(source_path)
        preparation = source.get('native_root_prepare_candidate', {})
        if (source.get('bringup_only') is not True or source.get('kind') != 'os' or
                not isinstance(preparation, dict) or preparation.get('write_authority') is not write or
                not isinstance(preparation.get('initial_os'), dict)):
            raise ValueError('Select the exact initial inspection and publication build roles')
        if (role=='commission')!=(source.get('native_initial_commission')==dict(format=1,
                fixed_native_operation=True,host_plan_import=False,Root_publication=False,hardware_qualified=False)):
            raise ValueError('Select the exact isolated native commissioning build role')
        image = pack(payload, 'release', source['build_id'], 0x08000000, 0x08000000, 'nano4g-n58s')
        files['preparation/'+role+'.LOS'] = image
        files['preparation/'+role+'.json'] = prebuilt._dump(parameters.preparation_template(image))
        execution[role] = dict(kind='os', target_id='nano4g-n58s', build_id=source['build_id'],
            instruction_cache_policy=source['instruction_cache_policy'], native_usb_protocol=source['native_usb_protocol'],
            readonly_code_bytes=extent, readonly_code_sha256=_sha(payload[:extent]))
    files['preparation/execution.json'] = prebuilt._dump(execution)
    for name in PREVIOUS_FILES:
        files[name]=_read(Path(previous_stage)/name.removeprefix('previous/'),0x400000)
    for name in MAINTENANCE_FILES:
        parent=Path(prefix_maintenance) if name.startswith('maintenance/prefix/') else Path(initial_maintenance)
        files[name]=_read(parent/name.rsplit('/',1)[1],0x400000)
    for directory, names in ((stock_backup, BACKUP_FILES), (restored_cleanup, RETIREMENT_FILES)):
        for name in names:
            files[name]=_read(Path(directory)/name.rsplit('/',1)[1],0x400000)
    manifest = dict(format=FORMAT, target_id='nano4g-n58s', development_only=True,
        hardware_qualified=False, ordinary_installation=False, installation_authorized=False,
        device_admitted=False, files=_inventory(files))
    validate(manifest, files)
    destination = Path(output)
    if destination.is_symlink() or destination.exists():
        raise ValueError('Choose a new native initial package path')
    with zipfile.ZipFile(destination, 'x', compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr('manifest.json', prebuilt._dump(manifest))
        for name, data in sorted(files.items()):
            archive.writestr(name, data)
    package = load(destination)
    return dict(sha256=package['sha256'], manifest=manifest)
