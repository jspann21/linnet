"""Portable, explicitly private N58 development artifacts; never ordinary setup.

Consumption and per-installation binding require no compiler, source checkout,
USB access or device state. Package hashes establish byte consistency with the
selected package, not publisher authenticity or NAND admission. The ordinary
firmware bundle reader deliberately does not accept this format.
"""
import copy
import hashlib
import json
from pathlib import Path
import re
import stat
import struct
import tempfile
import zipfile
import zlib

from tools.studio.nano4_binding import bind_first_stage


FORMAT = 'linnet-n58-private-prebuilt-v1'
BACKUP_FORMAT = 'linnet-n58-private-prebuilt-v2'
MAX_BYTES = 8 * 1024 * 1024
FILES = frozenset({
    'loader/monitor.bin', 'loader/monitor.json',
    'loader/runtime/monitor.bin', 'loader/runtime/monitor.json',
    'loader/apple/monitor.bin', 'loader/apple/monitor.json',
    'stage/image.json', 'stage/monitor.img1', 'stage/monitor.packed',
    'maintenance/monitor.bin', 'maintenance/monitor.json',
    'native/image.json', 'native/N58DEV.BIN',
})
BACKUP_FILES = FILES | {'backup/monitor.bin', 'backup/monitor.json',
                        'inspection/monitor.bin', 'inspection/monitor.json'}
_HASH = re.compile('[0-9a-f]{64}')
_NATIVE_KEYS = frozenset({'format', 'target_id', 'kind', 'profile', 'build_id',
    'bytes', 'sha256', 'readonly_code_bytes', 'readonly_code_sha256'})
_NATIVE_POLICIES = frozenset({'physical-cache-off', 'owned-physical-icache',
                             'owned-identity-mmu-dcache'})


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _json(data):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError('Duplicate prebuilt JSON key')
            result[key] = value
        return result
    def constant(_value):
        raise ValueError('Invalid prebuilt JSON number')
    if not isinstance(data, bytes) or not 1 <= len(data) <= 65536:
        raise ValueError('Invalid prebuilt JSON bounds')
    try:
        value = json.loads(data, object_pairs_hook=pairs, parse_constant=constant)
    except (UnicodeError, RecursionError) as error:
        raise ValueError('Invalid prebuilt JSON encoding or depth') from error
    if not isinstance(value, dict):
        raise ValueError('Expected a prebuilt JSON object')
    return value


def _dump(value):
    return (json.dumps(value, sort_keys=True, indent=2, allow_nan=False) + '\n').encode('utf-8')


def _inventory(files):
    if not isinstance(files, dict) or set(files) not in (FILES, BACKUP_FILES) or any(
            not isinstance(value, bytes) or not value or len(value) > 0x00400000
            for value in files.values()) or sum(map(len, files.values())) > MAX_BYTES:
        raise ValueError('Invalid private prebuilt file set or bounds')
    return {name: dict(bytes=len(data), sha256=_sha(data)) for name, data in sorted(files.items())}


def validate(manifest, files):
    """Revalidate bytes without following any path stored inside a build report.

    The package must contain every referenced executable and child artifact.
    Validation establishes integrity. Execution and installation require
    separate authorization.
    """
    inventory = _inventory(files)
    expected_files = BACKUP_FILES if isinstance(manifest, dict) and manifest.get('format') == BACKUP_FORMAT else FILES
    if (not isinstance(manifest, dict) or set(manifest) != {
            'format', 'target_id', 'development_only', 'ordinary_installation',
            'durable_boot_state', 'files'} or manifest.get('format') not in (FORMAT, BACKUP_FORMAT) or
            set(files) != expected_files or
            manifest.get('target_id') != 'nano4g-n58s' or
            manifest.get('development_only') is not True or
            manifest.get('ordinary_installation') is not False or
            manifest.get('durable_boot_state') is not False or manifest.get('files') != inventory):
        raise ValueError('Private prebuilt package policy or inventory differs')
    # Parse every manifest strictly before passing it to existing artifact
    # readers. Filenames below are fixed constants, never archive-derived paths.
    reports = {name: _json(data) for name, data in files.items() if name.endswith('.json')}
    from tools.link.nano4_monitor import _boot_artifacts
    from tools.link.nano4_boot_install import _payload, _check_stage
    backup = inspection = None
    with tempfile.TemporaryDirectory(prefix='linnet-n58-prebuilt-') as temporary:
        root = Path(temporary)
        for name, data in files.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        runtime, _ = _boot_artifacts(root / 'loader')
        maintenance, _ = _payload(root / 'maintenance')
        if manifest['format'] == BACKUP_FORMAT:
            from tools.link.nano4_monitor import _artifacts
            from tools.link.nano4_boot_backup import _maintenance
            inspection, _ = _artifacts(root / 'inspection')
            if not {'read-nand-raw-row', 'verified-monitor-ram-update'} <= set(inspection.get('capabilities', [])):
                raise ValueError('Read-only preflight payload lacks required inspection or RAM update support')
            backup, _ = _maintenance(root / 'backup')
            if backup['apple_image_sha256'] != maintenance['apple_image_sha256']:
                raise ValueError('Backup and primary maintenance expect different Apple images')
    loader = reports['loader/monitor.json']
    stage = reports['stage/image.json']
    native = reports['native/image.json']
    embedded = runtime.get('development_image', {})
    if ('native-readonly-development-boot' not in runtime.get('capabilities', []) or
            runtime.get('development_only') is not True or
            runtime.get('durable_boot_state') is not False or
            stage.get('development_only') is not True or stage.get('durable_boot_state') is not False or
            stage.get('native_os_build_id') != embedded.get('build_id') or
            not isinstance(stage.get('installation_template'), dict)):
        raise ValueError('Expected an unbound private development first stage')
    # The binding routine checks the exact packed expansion, image/header
    # geometry, unique loader containment and descriptor/runtime identity.
    # This disposable value validates the template; it is never returned/stored.
    checked = bind_first_stage(loader, files['loader/monitor.bin'], stage,
        files['stage/monitor.img1'], files['stage/monitor.packed'], bytes([1]) * 32)
    if (stage['installation_template'] != maintenance.get('installation_template') or
            checked['image_report']['installation_binding']['template_descriptor'] !=
            stage['installation_template'].get('descriptor')):
        raise ValueError('Prebuilt maintenance and first-stage templates differ')
    _check_stage(maintenance, loader, stage, files['stage/monitor.img1'],
                 files['stage/monitor.packed'], restore=True)
    data = files['native/N58DEV.BIN']
    header, code = data[:128], data[128:]
    if (not 192 <= len(data) <= 0x00400000 or not _NATIVE_KEYS <= set(native) or
            set(native) - (_NATIVE_KEYS | {'execution'}) or
            native.get('format') != 'linnet-n58-prebuilt-native-v1' or
            native.get('target_id') != 'nano4g-n58s' or native.get('kind') != 'os' or
            native.get('profile') != 'release' or not isinstance(native.get('build_id'), str) or
            not _HASH.fullmatch(native['build_id']) or
            native['build_id'] != embedded.get('build_id') or native.get('bytes') != len(code) or
            native.get('sha256') != _sha(code) or
            type(native.get('readonly_code_bytes')) is not int or
            not 64 <= native['readonly_code_bytes'] <= len(code) or
            native.get('readonly_code_sha256') != _sha(code[:native['readonly_code_bytes']]) or
            header[:8] != b'LNN4DEV1' or
            struct.unpack_from('<6I', header, 8) != (1, 128, 1285, 1, len(code), zlib.crc32(code)) or
            header[32:64].hex() != native['build_id'] or header[64:96].hex() != native['sha256'] or
            struct.unpack_from('<II', header, 96) != (0x08000000, 0x08000000) or any(header[104:124]) or
            struct.unpack_from('<I', header, 124)[0] != zlib.crc32(header[:124]) or
            embedded.get('bytes') != len(data) or embedded.get('sha256') != _sha(data) or
            embedded.get('header') != header.hex()):
        raise ValueError('Private native image differs from the packaged runtime')
    execution = native.get('execution')
    if 'execution' in native and (not isinstance(execution, dict) or
            set(execution) != {'native_usb_protocol', 'instruction_cache_policy'} or
            type(execution.get('native_usb_protocol')) is not int or
            not 1 <= execution['native_usb_protocol'] <= 30 or
            not isinstance(execution.get('instruction_cache_policy'), str) or
            execution.get('instruction_cache_policy') not in _NATIVE_POLICIES):
        raise ValueError('Unsupported prebuilt native observation ABI or memory policy')
    # Recover the known fixed image structure without reading image_entry.S
    # from a developer checkout. Package inventory pins the prebuilt entry code.
    image = files['stage/monitor.img1']
    entry_bytes = stage.get('entry_bytes')
    if (type(entry_bytes) is not int or not 32 <= entry_bytes <= 1024 or
            image[0x600:0xc00] != bytes.fromhex('0000a0e1') * 384 or
            image.find(files['loader/monitor.bin']) != 0xc00 + entry_bytes or
            image[0x40:0x50] != bytes.fromhex('9711b59214344bf231cf20fb2bfaf6a9') or
            any(image[0x50:0x600])):
        raise ValueError('Invalid private prebuilt entry geometry')
    return dict(loader=copy.deepcopy(loader), runtime=copy.deepcopy(runtime),
                stage=copy.deepcopy(stage), maintenance=copy.deepcopy(maintenance),
                native=copy.deepcopy(native), backup=copy.deepcopy(backup), inspection=copy.deepcopy(inspection),
                development_only=True, ordinary_installation=False)


def load(path, *, expected_sha256=None):
    """Read a bounded ZIP; no extraction, compiler or device dependencies."""
    path = Path(path)
    if path.is_symlink() or not path.is_file() or not 1 <= path.stat().st_size <= MAX_BYTES:
        raise ValueError('Invalid private prebuilt archive bounds/type')
    with path.open('rb') as reader:
        raw = reader.read(MAX_BYTES + 1)
    if not 1 <= len(raw) <= MAX_BYTES:
        raise ValueError('Private prebuilt archive changed beyond its read bound')
    if expected_sha256 is not None and (not isinstance(expected_sha256, str) or
            not _HASH.fullmatch(expected_sha256) or _sha(raw) != expected_sha256):
        raise ValueError('Private prebuilt archive hash differs')
    import io
    try:
        with zipfile.ZipFile(io.BytesIO(raw)) as bundle:
            entries = bundle.infolist()
            names = [item.filename for item in entries]
            names_set = set(names)
            if (len(entries) != len(names_set) or
                    names_set not in (FILES | {'manifest.json'}, BACKUP_FILES | {'manifest.json'})):
                raise ValueError('Private prebuilt archive has missing, extra or duplicate paths')
            if sum(item.file_size for item in entries) > MAX_BYTES:
                raise ValueError('Private prebuilt archive expands beyond its bound')
            for item in entries:
                kind = stat.S_IFMT(item.external_attr >> 16)
                if (item.flag_bits & 1 or item.is_dir() or kind not in (0, stat.S_IFREG) or
                        item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) or
                        not 1 <= item.file_size <= 0x00400000):
                    raise ValueError('Invalid private prebuilt ZIP entry')
            manifest = _json(bundle.read('manifest.json'))
            files = {name: bundle.read(name) for name in names_set - {'manifest.json'}}
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError, EOFError, zlib.error) as error:
        raise ValueError('Unreadable private prebuilt archive') from error
    identity = validate(manifest, files)
    return dict(sha256=_sha(raw), manifest=manifest, files=files, identity=identity)


def bind(package, installation_id):
    """Return changed prebuilt bytes after independently revalidating the input."""
    identity = validate(package['manifest'], package['files'])
    files = package['files']
    result = bind_first_stage(identity['loader'], files['loader/monitor.bin'], identity['stage'],
        files['stage/monitor.img1'], files['stage/monitor.packed'], installation_id)
    from tools.link.nano4_boot_install import _check_stage
    _check_stage(identity['maintenance'], result['loader_report'], result['image_report'],
                 result['image'], result['packed'])
    return result


def native_image(package):
    """Return exact observation inputs without reopening a developer build path.

    This is artifact validation only, not proof that a device is running it.
    Older private bundles lacking an explicit transport ABI remain readable for
    binding, but cannot select USB requests or infer a cache policy by guessing.
    """
    identity = validate(package['manifest'], package['files'])
    native = identity['native']
    if 'execution' not in native:
        raise ValueError('This prebuilt bundle has no explicit native observation ABI')
    report = dict(bringup_only=True, target_id=native['target_id'], kind=native['kind'],
        profile=native['profile'], build_id=native['build_id'], **native['execution'],
        image=dict(format='native-bringup-raw', load_address=0x08000000,
            entry_address=0x08000000, build_id=native['build_id'],
            payload_bytes=native['bytes'], sha256=native['sha256']))
    return report, package['files']['native/N58DEV.BIN'][128:], native['readonly_code_bytes']


def create(loader_directory, stage_directory, maintenance_directory, development_directory, output,
           *, backup_directory=None, inspection_directory=None):
    """Package existing exact build outputs; this function never builds code."""
    from tools.link.nano4_monitor import _boot_artifacts, _output
    from tools.link.nano4_dfu import _candidate_image
    from tools.link.nano4_boot_install import _payload
    from tools.link.nano4_native_os import _image
    from tools.studio.nano4_development import load as development_load
    if (backup_directory is None) != (inspection_directory is None):
        raise ValueError('A backup-capable bundle requires its separate read-only inspection payload')
    _boot_artifacts(loader_directory)
    _candidate_image(loader_directory, stage_directory)
    _payload(maintenance_directory)
    development, _ = development_load(development_directory)
    report, code, readonly = _image(development['source_build_report'])
    native = dict(format='linnet-n58-prebuilt-native-v1', target_id='nano4g-n58s',
        kind=report['kind'], profile=report['profile'], build_id=report['build_id'],
        bytes=len(code), sha256=_sha(code), readonly_code_bytes=readonly,
        readonly_code_sha256=_sha(code[:readonly]), execution=dict(
            native_usb_protocol=report['native_usb_protocol'],
            instruction_cache_policy=report['instruction_cache_policy']))
    roots = {'loader': Path(loader_directory), 'stage': Path(stage_directory),
             'maintenance': Path(maintenance_directory), 'native': Path(development_directory)}
    if backup_directory is not None:
        roots['backup'] = Path(backup_directory)
        roots['inspection'] = Path(inspection_directory)
    files = {}
    for name in (BACKUP_FILES if backup_directory is not None else FILES) - {'native/image.json'}:
        parent, relative = name.split('/', 1)
        path = roots[parent] / relative
        if path.is_symlink() or not path.is_file() or not 1 <= path.stat().st_size <= 0x00400000:
            raise ValueError('Invalid private prebuilt source: ' + name)
        with path.open('rb') as reader:
            files[name] = reader.read(0x00400001)
        if not 1 <= len(files[name]) <= 0x00400000:
            raise ValueError('Private prebuilt source changed beyond its read bound: ' + name)
    files['native/image.json'] = _dump(native)
    manifest = dict(format=BACKUP_FORMAT if backup_directory is not None else FORMAT,
                    target_id='nano4g-n58s', development_only=True,
                    ordinary_installation=False, durable_boot_state=False, files=_inventory(files))
    validate(manifest, files)
    destination = _output(output)
    # Exclusive publication; a private development bundle cannot replace a
    # different selected/reviewed package. No firmware release is performed.
    with destination.open('xb') as writer:
        with zipfile.ZipFile(writer, 'w', compression=zipfile.ZIP_DEFLATED) as bundle:
            bundle.writestr('manifest.json', _dump(manifest))
            for name, data in sorted(files.items()):
                bundle.writestr(name, data)
        writer.flush()
        import os
        os.fsync(writer.fileno())
    return load(destination)
