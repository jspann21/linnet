"""Durable Windows host preparation for the private native initial package.

Only immutable host artifacts are resumed. Saved plans never represent device
identity, NAND admission or completed installation, and no device is opened.
"""
from pathlib import Path
import re
import secrets

from tools.studio import nano4_native_initial as initial
from tools.studio import nano4_setup_cache as cache
from tools.studio import nano4_prebuilt as prebuilt

FORMAT = 'linnet-n58-native-initial-preparation-v1'
READY = 'linnet-n58-native-initial-artifacts-ready-v1'


def _scope():
    return cache._scope().parent/'native-initial'


def _path(path):
    path = Path(path)
    if (not path.is_absolute() or '..' in path.parts or path.name != 'preparation.json' or
            not re.fullmatch('[0-9a-f]{32}', path.parent.name) or path.parent.parent != _scope()):
        raise ValueError('Native initial preparation is outside its host cache')
    cache._guard(path)
    return path


def _plan(package, result, transaction_id):
    record = dict(format=FORMAT, target_id='nano4g-n58s', transaction_id=transaction_id,
        installation_id=result['installation_id'], package_sha256=package['sha256'],
        descriptor_sha256=result['descriptor_sha256'], artifacts=initial._inventory(result['files'], bound=True),
        development_only=True, ordinary_installation=False, device_admitted=False,
        device_writes_started=False, installation_complete=False)
    record['predecessor'] = 'apple'
    return record


def _resume(path, progress):
    record_bytes = cache._read(path, 65536)
    record = prebuilt._json(record_bytes)
    installation_id = record.get('installation_id')
    if (not isinstance(installation_id, str) or not re.fullmatch('[0-9a-f]{64}', installation_id) or
            installation_id in ('0'*64, 'f'*64)):
        raise ValueError('Invalid saved native initial installation ID')
    package = initial.load(path.parent/'package.zip', expected_sha256=record.get('package_sha256'))
    result = initial.bind(package, bytes.fromhex(installation_id))
    if record != _plan(package, result, path.parent.name):
        raise ValueError('Saved native initial plan differs from its exact package and artifacts')
    for index, (name, data) in enumerate(sorted(result['files'].items()), 1):
        progress(f'Preparing native iPod artifacts: {index}/{len(result["files"])}')
        cache._write_exact(path.parent/'artifacts'/name, data)
    for name, data in result['files'].items():
        if cache._read(path.parent/'artifacts'/name, len(data)) != data:
            raise OSError('Complete native initial artifact readback differs')
    ready = dict(format=READY, target_id='nano4g-n58s',
        preparation_sha256=initial._sha(record_bytes), package_sha256=package['sha256'],
        installation_id=installation_id, descriptor_sha256=result['descriptor_sha256'],
        phase='native-initial-artifacts-ready', needs_device_admission=True,
        device_admitted=False, device_writes_started=False,
        ordinary_installation=False, installation_complete=False)
    cache._write_exact(path.parent/'ready.json', prebuilt._dump(ready))
    return dict(ready, path=str(path), artifacts_directory=str(path.parent/'artifacts'))


def prepare(package_path, *, progress=lambda message: None):
    """Save the package and random ID before publishing any bound artifact."""
    package = initial.load(package_path)
    result = initial.bind(package, secrets.token_bytes(32))
    directory = _scope()/secrets.token_hex(16)
    cache._guard(directory)
    directory.mkdir(parents=True, exist_ok=False)
    with cache._exclusive(directory):
        selected = cache._read(package_path, initial.MAX_BYTES)
        if initial._sha(selected) != package['sha256']:
            raise ValueError('Selected native initial package changed during preparation')
        cache._write_exact(directory/'package.zip', selected)
        cache._write_exact(directory/'preparation.json', prebuilt._dump(_plan(package, result, directory.name)))
        return _resume(directory/'preparation.json', progress)


def resume(path, *, progress=lambda message: None):
    """Recreate missing host artifacts, refusing changed existing artifacts."""
    path = _path(path)
    with cache._exclusive(path.parent):
        return _resume(path, progress)


def inputs(path):
    """Return fully revalidated bytes to an independently admitted coordinator."""
    path = _path(path)
    with cache._exclusive(path.parent):
        ready = _resume(path, lambda message: None)
        package = initial.load(path.parent/'package.zip', expected_sha256=ready['package_sha256'])
        result = initial.bind(package, bytes.fromhex(ready['installation_id']))
        return dict(ready=ready, files=result['files'], template_files=package['files'],
                    apple_predecessor=result['apple_predecessor'])


def _execution(files, role):
    if role not in initial.PREPARATION_ROLES:
        raise ValueError('Select a native preparation role present in the exact package')
    metadata = prebuilt._json(files['preparation/execution.json'])[role]
    payload = files['preparation/'+role+'.LOS'][128:]
    metadata = dict(metadata, readonly_code_sha256=initial._sha(payload[:metadata['readonly_code_bytes']]))
    return metadata, payload, metadata['readonly_code_bytes']


def observation_report(path, role):
    path = _path(path)
    selected = inputs(path)
    _execution(selected['files'], role)
    destination = path.parent/(role+'-observation.json')
    cache._write_exact(destination, prebuilt._dump(_observation(selected['ready'], role)))
    return str(destination)


def _observation(ready, role):
    return dict(
        format='linnet-n58-native-initial-observation-v1', target_id='nano4g-n58s', role=role,
        package_sha256=ready['package_sha256'], installation_id=ready['installation_id'],
        development_only=True, ordinary_installation=False)


def observation_inputs(path):
    path = Path(path)
    if path.name not in ('inspect-observation.json', 'initialize-observation.json','commission-observation.json'):
        raise ValueError('Expected native initial observation inputs')
    preparation = _path(path.with_name('preparation.json'))
    selected = inputs(preparation)
    role = path.name.removesuffix('-observation.json')
    expected = _observation(selected['ready'], role)
    if prebuilt._json(cache._read(path, 65536)) != expected:
        raise ValueError('Native initial observation selection changed')
    return _execution(selected['files'], role)


def observe_inspection(path, launch_receipt, location, receipt):
    """Verify an already submitted inspector without replaying its RAM upload."""
    selected = inputs(path)
    files = selected['files']
    report = prebuilt._json(files['inspection/monitor.json'])
    saved = prebuilt._json(cache._read(launch_receipt, 65536))
    if (saved.get('format') != 'linnet-n58-monitor-launch-v1' or
            saved.get('persistent_writes') is not False or
            saved.get('build_id') != report['build_id'] or
            saved.get('loader_build_id') != report['build_id'] or
            saved.get('image_sha256') != initial._sha(files['inspection/monitor.dfu']) or
            type(saved.get('blocks_sent')) is not int or saved['blocks_sent'] <= 0):
        raise ValueError('Saved Nano inspector launch differs from the selected installation')
    from tools.link.nano4_dfu import observe_image
    observed = observe_image(report, location)
    from tools.studio.installer import _save
    result = dict(observed, format='linnet-n58-stock-inspection-observation-v1',
        package_sha256=selected['ready']['package_sha256'],
        installation_id=selected['ready']['installation_id'], usb_location=location,
        launch_receipt=str(launch_receipt), ram_upload_repeated=False)
    _save(Path(receipt), result, durable=True)
    return result


def launch_inspection(path, receipt):
    """RAM-only DFU entry of the exact prebuilt read-only SRAM inspector."""
    selected = inputs(path)
    from tools.link.nano4_dfu import _launch_image
    files = selected['files']
    report = prebuilt._json(files['inspection/monitor.json'])
    return _launch_image(report, bytearray(files['inspection/monitor.dfu']), receipt, expected=report)


def launch_preparation(path, role, receipt):
    """Use the bundled RAM stub; never invoke a compiler or publish a Root."""
    path = _path(path)
    selected = inputs(path)
    report, payload, extent = _execution(selected['files'], role)
    observation = path.parent/(role+'-observation.json')
    cache._write_exact(observation, prebuilt._dump(_observation(selected['ready'], role)))
    files = selected['files']
    from tools.link.nano4_native_os import _launch_prepared
    return _launch_prepared(prebuilt._json(files['inspection/monitor.json']), files['inspection/monitor.bin'],
        report, payload, extent, files['preparation/'+role+'-entry.bin'], receipt, build_report=str(observation))


def pending():
    """List validated host preparations; never infer a physical device match."""
    scope = _scope()
    cache._guard(scope)
    found = []
    for path in scope.glob('*/preparation.json'):
        path = _path(path)
        with cache._exclusive(path.parent):
            record = prebuilt._json(cache._read(path, 65536))
            installation_id = record.get('installation_id')
            if (not isinstance(installation_id, str) or not re.fullmatch('[0-9a-f]{64}', installation_id) or
                    installation_id in ('0'*64, 'f'*64)):
                raise ValueError('Invalid saved native initial installation ID')
            package = initial.load(path.parent/'package.zip', expected_sha256=record.get('package_sha256'))
            result = initial.bind(package, bytes.fromhex(installation_id))
            if record != _plan(package, result, path.parent.name):
                raise ValueError('Saved native initial preparation requires inspection')
            found.append(dict(path=str(path), installation_id=installation_id,
                package_sha256=package['sha256'], needs_device_admission=True,
                installation_complete=False))
    return found


def transaction_directory(path):
    """Bind native device-session receipts to the existing private output scope."""
    path=_path(path);selected=inputs(path)
    marker=cache.transaction_output(cache._scope().parent/'transactions'/path.parent.name/'native-selection.json')
    cache._write_exact(marker,prebuilt._dump(dict(format='linnet-n58-native-initial-session-v1',
        preparation=str(path),package_sha256=selected['ready']['package_sha256'],
        installation_id=selected['ready']['installation_id'],installation_complete=False)))
    return str(marker.parent)
