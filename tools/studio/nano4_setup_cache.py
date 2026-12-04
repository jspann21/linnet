"""Durable host preparation for private prebuilt N58 artifacts.

This is the artifact stage of setup, not device identity/admission, flash resume,
an installed-state receipt or an ordinary installation path. No USB, NAND or
media calls are made. In particular a saved port or model is not a device key.
"""
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import re
import secrets
import stat

from tools.studio import nano4_prebuilt as prebuilt


FORMAT = 'linnet-n58-prebuilt-preparation-v1'


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _scope():
    base = Path(os.environ.get('LOCALAPPDATA', Path.home() / 'AppData/Local'))
    if not base.is_absolute():
        raise ValueError('The Windows installation cache requires an absolute directory')
    return base / 'Linnet/Installer/nano4g-n58s/prebuilt'


def _guard(path):
    # Host cache validation must not import the media publisher (or depend on
    # its codecs). Inspect the literal ancestry before following any links.
    path = Path(os.path.abspath(path))
    cursor = Path(path.anchor)
    for component in (None, *path.parts[1:]):
        if component is not None:
            cursor /= component
        try:
            info = cursor.lstat()
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
            raise ValueError('Linked prebuilt cache path refused: ' + str(cursor))


def _read(path, maximum):
    path = Path(path)
    _guard(path)
    if not path.is_file() or not 1 <= path.stat().st_size <= maximum:
        raise ValueError('Invalid saved prebuilt file: ' + path.name)
    with path.open('rb') as reader:
        result = reader.read(maximum + 1)
    if not 1 <= len(result) <= maximum:
        raise ValueError('Saved prebuilt file changed while reading')
    return result


def _write_exact(path, data):
    """Publish immutable bytes with readback; never replace different bytes."""
    path = Path(path)
    _guard(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    _guard(path)
    if path.exists():
        if _read(path, len(data)) != data:
            raise ValueError('Existing prebuilt bytes differ: ' + path.name)
        return
    temporary = path.with_name('.' + path.name + '.' + secrets.token_hex(16) + '.tmp')
    _guard(temporary)
    try:
        with temporary.open('xb') as writer:
            writer.write(data)
            writer.flush()
            os.fsync(writer.fileno())
        if _read(temporary, len(data)) != data:
            raise OSError('Prebuilt staging readback failed')
        _guard(path)
        if os.name == 'nt':
            import ctypes
            move = ctypes.WinDLL('kernel32', use_last_error=True).MoveFileExW
            move.argtypes = (ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32)
            move.restype = ctypes.c_int
            # WRITE_THROUGH without REPLACE_EXISTING. Even another cooperating
            # operation cannot silently replace this selected package or ID.
            if not move(str(temporary), str(path), 0x8):
                raise ctypes.WinError(ctypes.get_last_error())
        else:
            os.link(temporary, path)
            temporary.unlink()
        with path.open('r+b') as saved:
            os.fsync(saved.fileno())
        if _read(path, len(data)) != data:
            raise OSError('Published prebuilt readback failed')
    finally:
        # Only this operation's unpredictable, fixed-parent temporary path.
        _guard(temporary)
        temporary.unlink(missing_ok=True)


@contextmanager
def _exclusive(directory):
    """The OS releases this lock after a process crash; no stale PID inference."""
    path = Path(directory) / '.lock'
    _guard(path)
    if os.name == 'nt':
        import ctypes
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.CreateFileW.argtypes = (ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32,
                                      ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p)
        kernel.CreateFileW.restype = ctypes.c_void_p
        kernel.CloseHandle.argtypes = (ctypes.c_void_p,)
        kernel.CloseHandle.restype = ctypes.c_int
        handle = kernel.CreateFileW(str(path), 0xc0000000, 0, None, 4, 0x80, None)
        if handle == ctypes.c_void_p(-1).value:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            yield
        finally:
            kernel.CloseHandle(handle)
    else:
        import fcntl
        with path.open('a+b') as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            yield


def _artifacts(package, installation_id):
    bound = prebuilt.bind(package, bytes.fromhex(installation_id))
    files = dict(package['files'])
    files.update({
        'loader/monitor.bin': bound['loader'],
        'loader/monitor.json': prebuilt._dump(bound['loader_report']),
        'stage/monitor.img1': bound['image'],
        'stage/monitor.packed': bound['packed'],
        'stage/image.json': prebuilt._dump(bound['image_report']),
    })
    return files


def _plan(package, installation_id, transaction_id, files):
    return dict(format=FORMAT, target_id='nano4g-n58s', development_only=True,
        ordinary_installation=False, device_admitted=False, device_writes_started=False,
        transaction_id=transaction_id, installation_id=installation_id,
        package_sha256=package['sha256'], artifacts=prebuilt._inventory(files))


def _path(path):
    path = Path(path)
    if (not path.is_absolute() or '..' in path.parts or path.name != 'preparation.json' or
            not re.fullmatch('[0-9a-f]{32}', path.parent.name) or path.parent.parent != _scope()):
        raise ValueError('Prebuilt preparation is outside its host cache directory')
    _guard(path)
    return path


def _resume(path, *, progress):
    record_bytes = _read(path, 65536)
    record = prebuilt._json(record_bytes)
    if (not isinstance(record.get('installation_id'), str) or
            not re.fullmatch('[0-9a-f]{64}', record['installation_id']) or
            record['installation_id'] in ('0' * 64, 'f' * 64)):
        raise ValueError('Invalid saved prebuilt installation ID')
    root = path.parent
    # Pin the package copy before examining it. Rebinding always uses this
    # immutable selection, not a possibly replaced ZIP chosen in a new window.
    package = prebuilt.load(root / 'package.zip', expected_sha256=record.get('package_sha256'))
    files = _artifacts(package, record['installation_id'])
    expected = _plan(package, record['installation_id'], root.name, files)
    if record != expected:
        raise ValueError('Saved prebuilt preparation changed its policy or exact artifacts')
    for number, (name, data) in enumerate(sorted(files.items()), 1):
        progress(f'Preparing iPod artifacts: {number}/{len(files)}')
        _write_exact(root / 'artifacts' / name, data)
    # A readiness file is evidence of host preparation only. Re-read every file
    # even when this marker survived a crash; never infer current bytes from it.
    for name, data in files.items():
        if _read(root / 'artifacts' / name, len(data)) != data:
            raise ValueError('Prepared iPod artifacts changed during readback')
    ready = dict(format='linnet-n58-prebuilt-ready-v1', preparation_sha256=_sha(record_bytes),
        installation_id=record['installation_id'], phase='prebuilt-artifacts-ready',
        complete=False, needs_device_admission=True, device_writes_started=False,
        ordinary_installation=False)
    _write_exact(root / 'ready.json', prebuilt._dump(ready))
    return dict(ready, path=str(path), artifacts_directory=str(root / 'artifacts'),
                package_sha256=package['sha256'])


def resume(path, *, progress=lambda _message: None):
    """Resume host artifact preparation; never resume a device mutation."""
    path = _path(path)
    with _exclusive(path.parent):
        return _resume(path, progress=progress)


def native_image(path):
    """Validate a saved selection and return portable native observation inputs.

    The installation ID and ready marker confer no device identity or admission.
    The caller must separately observe the exact native build/code on the device.
    """
    path = _path(path)
    with _exclusive(path.parent):
        prepared = _resume(path, progress=lambda _message: None)
        package = prebuilt.load(path.parent / 'package.zip',
                               expected_sha256=prepared['package_sha256'])
        return prebuilt.native_image(package)


def publication_inputs(path):
    """Return the exact private media envelope from a saved prebuilt selection.

    This is host artifact validation only. The publisher must independently
    refresh the Apple-mode volume before accessing it.
    """
    path = _path(path)
    with _exclusive(path.parent):
        prepared = _resume(path, progress=lambda _message: None)
        package = prebuilt.load(path.parent / 'package.zip',
                               expected_sha256=prepared['package_sha256'])
        native, _, _ = prebuilt.native_image(package)
        data = package['files']['native/N58DEV.BIN']
        return dict(format='linnet-n58-prebuilt-publication-v1', target_id='nano4g-n58s',
            bringup_only=True, installation_authorized=False, durable_boot_state=False,
            package_sha256=prepared['package_sha256'], installation_id=prepared['installation_id'],
            build_id=native['build_id'], bytes=len(data), sha256=_sha(data),
            header=data[:128].hex()), data


def transaction_output(path):
    """Bound device-session output to this app's private transaction cache."""
    path = Path(os.path.abspath(path))
    scope = _scope().parent / 'transactions'
    if not path.is_relative_to(scope):
        raise ValueError('Nano session output is outside its transaction cache')
    parts = path.relative_to(scope).parts
    if len(parts) < 2 or not re.fullmatch('[0-9a-f]{32}', parts[0]):
        raise ValueError('Nano session output requires an explicit transaction')
    _guard(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    _guard(path)
    return path


def transaction_directory(path):
    """Prepare a host session directory; selection confers no device admission."""
    path = _path(path)
    with _exclusive(path.parent):
        prepared = _resume(path, progress=lambda _message: None)
        marker = transaction_output(_scope().parent / 'transactions' /
                                    path.parent.name / 'selection.json')
        _write_exact(marker, prebuilt._dump(dict(
            format='linnet-n58-private-session-v1', preparation=str(path),
            package_sha256=prepared['package_sha256'],
            installation_id=prepared['installation_id'],
            device_admitted=False, ordinary_installation=False)))
        return str(marker.parent)


def _observation_record(prepared):
    return dict(format='linnet-n58-prebuilt-observation-v1', target_id='nano4g-n58s',
        package_sha256=prepared['package_sha256'], installation_id=prepared['installation_id'],
        development_only=True, ordinary_installation=False)


def observation_report(path):
    """Create cache-bound observation inputs without a developer build path."""
    path = _path(path)
    with _exclusive(path.parent):
        prepared = _resume(path, progress=lambda _message: None)
        destination = path.parent / 'native-observation.json'
        _write_exact(destination, prebuilt._dump(_observation_record(prepared)))
        return str(destination)


def observation_inputs(path):
    """Revalidate the selected package and ID; never accept cached device proof."""
    path = Path(path)
    if path.name != 'native-observation.json':
        raise ValueError('Expected private prebuilt observation inputs')
    preparation = _path(path.with_name('preparation.json'))
    with _exclusive(preparation.parent):
        prepared = _resume(preparation, progress=lambda _message: None)
        if prebuilt._json(_read(path, 65536)) != _observation_record(prepared):
            raise ValueError('Private prebuilt observation selection changed')
        package = prebuilt.load(preparation.parent / 'package.zip',
                               expected_sha256=prepared['package_sha256'])
        return prebuilt.native_image(package)


def prepare(package_path, *, progress=lambda _message: None):
    """Save the selected package/ID before publishing any bound artifacts."""
    package = prebuilt.load(package_path)
    # Random installation identity is generated once, then made durable before
    # any bound artifact is published. It is not proof of an attached device.
    installation_id, transaction_id = secrets.token_hex(32), secrets.token_hex(16)
    files = _artifacts(package, installation_id)
    directory = _scope() / transaction_id
    _guard(directory)
    directory.mkdir(parents=True, exist_ok=False)
    with _exclusive(directory):
        selected = _read(package_path, prebuilt.MAX_BYTES)
        if _sha(selected) != package['sha256']:
            raise ValueError('Selected prebuilt package changed during preparation')
        _write_exact(directory / 'package.zip', selected)
        _write_exact(directory / 'preparation.json', prebuilt._dump(
            _plan(package, installation_id, transaction_id, files)))
        return _resume(directory / 'preparation.json', progress=progress)


def pending():
    """List host preparations only; no serial/port matching or device probing."""
    scope = _scope()
    _guard(scope)
    result = []
    for path in sorted(scope.glob('*/preparation.json')):
        _path(path)
        value = prebuilt._json(_read(path, 65536))
        if (value.get('format') != FORMAT or value.get('transaction_id') != path.parent.name or
                value.get('device_admitted') is not False or value.get('device_writes_started') is not False):
            raise ValueError('Unrecognized prebuilt preparation requires inspection')
        result.append(dict(path=str(path), installation_id=value.get('installation_id'),
                           package_sha256=value.get('package_sha256'), needs_device_admission=True))
    return result
