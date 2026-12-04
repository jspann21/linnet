"""Prepare a NEW unbound installation template with a selected Recovery image.

Developer packaging only. This does not migrate an installed namespace or
change the frozen startup executable. Existing bind_first_stage still permits
only installation-ID/CRC changes to its selected immutable template. No device
access, upload or maintenance admission occurs here.
"""
import copy
import hashlib
from pathlib import Path


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def create(installation_package, recovery_directory, output):
    from tools.studio import nano4_native_initial as initial
    from tools.studio.nano4_recovery_package import load as load_recovery
    from tools.link.nano4_recovery_installation import inspect, template
    from tools.studio.nano4_binding import bind_first_stage, canonicalize_first_stage
    from tools.link.nano4_dfu import _candidate_image
    from tools.link.nano4_monitor import _output, _boot_artifacts
    package = initial.load(installation_package)
    recovery, image_r = load_recovery(recovery_directory)
    if recovery.get('native_boot_candidate') is not True:
        raise ValueError('Fresh native installation requires a complete standalone Recovery role')
    files = {name:data for name,data in package['files'].items() if name.startswith(('loader/', 'stage/'))}
    old_loader = initial.prebuilt._json(files['loader/monitor.json'])
    old_stage = initial.prebuilt._json(files['stage/image.json'])
    loader = files['loader/monitor.bin']
    image, packed = files['stage/monitor.img1'], files['stage/monitor.packed']
    binding = old_loader.get('installation', {})
    offset = binding.get('offset_in_monitor')
    if type(offset) is not int or not 0 <= offset <= len(loader)-256:
        raise ValueError('Missing unbound installation descriptor')
    old_record = loader[offset:offset+256]
    old = inspect(old_record, require_bound=False)
    if old['bound'] or binding.get('bound') is not False or old_stage.get('installation_binding'):
        raise ValueError('Recovery selection is allowed only for a new unbound installation template')
    if not old['development'] or old['recovery_sha256'] == recovery['sha256']:
        raise ValueError('Select a distinct development Recovery for the fresh template')
    # The existing binder authenticates all input executable/IMG1/runtime
    # extents before accepting even a diagnostic installation-ID binding.
    probe_id = bytes.fromhex('12'*32)
    bind_first_stage(old_loader, loader, old_stage, image, packed, probe_id)
    record = template(bytes.fromhex(recovery['build_id']), bytes.fromhex(recovery['sha256']),
        bytes.fromhex(old['apple_sha256']), len(image_r), old['entry_address'], development=old['development'])
    at = image.find(loader)
    if at < 0 or at != image.rfind(loader) or at != packed.find(loader) or at != packed.rfind(loader):
        raise ValueError('Frozen startup executable is not uniquely embedded')
    image_at = at+offset
    if (old_stage.get('installation_template', {}).get('offset_in_image') != image_at or
            old_stage['installation_template'].get('offset_in_packed') != image_at):
        raise ValueError('The frozen image descriptor positions differ')
    next_loader = loader[:offset]+record+loader[offset+256:]
    next_image = image[:image_at]+record+image[image_at+256:]
    next_packed = packed[:image_at]+record+packed[image_at+256:]
    loader_report, stage_report = copy.deepcopy(old_loader), copy.deepcopy(old_stage)
    loader_report['sha256'] = _sha(next_loader)
    loader_report['installation']['sha256'] = _sha(record)
    loader_report['recovery_image'].update(build_id=recovery['build_id'], bytes=len(image_r), sha256=recovery['sha256'])
    stage_report.update(sha256=_sha(next_image), packed_sha256=_sha(next_packed),
        boot_block_logical_sha256=_sha(next_image.ljust(128*1536,b'\0')))
    stage_report['installation_template']['descriptor'] = record.hex()
    check = bind_first_stage(loader_report, next_loader, stage_report, next_image, next_packed, probe_id)
    canonical_image, canonical_packed = canonicalize_first_stage(check['image_report'],check['image'],check['packed'])
    if canonical_image != next_image or canonical_packed != next_packed:
        raise ValueError('New template does not preserve ordinary ID-only binding')
    files.update({'loader/monitor.bin':next_loader, 'loader/monitor.json':initial.prebuilt._dump(loader_report),
        'stage/monitor.img1':next_image, 'stage/monitor.packed':next_packed,
        'stage/image.json':initial.prebuilt._dump(stage_report),
        'loader/recovery/RECOVERY.LOS':image_r,
        'loader/recovery/image.json':initial.prebuilt._dump(recovery)})
    root = _output(output)
    root.mkdir(exist_ok=False)
    for name,data in files.items():
        path = root/name
        path.parent.mkdir(parents=True,exist_ok=True)
        path.write_bytes(data)
    # Validate through the same public packaging readers consumers use.
    _boot_artifacts(root/'loader')
    _candidate_image(root/'loader',root/'stage')
    evidence = dict(format='linnet-n58-fresh-recovery-template-v1', device_access=False,
        installed_namespace_migration=False, startup_executable_changed=False,
        frozen_startup_build_id=old_loader['build_id'], source_package_sha256=package['sha256'],
        previous_recovery_sha256=old['recovery_sha256'], recovery=recovery,
        descriptor_offset=offset, image_descriptor_offset=image_at,
        descriptor_sha256=_sha(record), loader_sha256=_sha(next_loader),
        image_sha256=_sha(next_image), packed_sha256=_sha(next_packed),
        immutable_loader_bytes_sha256=_sha(loader[:offset]+loader[offset+256:]),
        immutable_image_bytes_sha256=_sha(image[:image_at]+image[image_at+256:]),
        hardware_qualified=False)
    (root/'template.json').write_bytes(initial.prebuilt._dump(evidence))
    return evidence
