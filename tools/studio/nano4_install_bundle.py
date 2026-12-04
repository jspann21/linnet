"""Build a matching Nano stock installer from explicit, verified local inputs.

This is a host-only maintainer operation. The resulting candidate still needs
physical lifecycle qualification before release. Device admission remains with
the existing installer and native firmware.
"""
import hashlib
import json
from pathlib import Path
import struct
import zlib

from tools.studio import nano4_native_initial as initial
from tools.studio import nano4_native_update as update
from tools.studio import nano4_initial_maintenance as maintenance
from tools.studio.nano4_recovery_package import load as load_recovery
from tools.studio.targets import ROOT


def _save(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def create(template_package, fallback_directory, os_build_report, output, work,
           *, progress=lambda message: None, first_stage_template=None):
    """Compile preparation roles for the exact User OS and Recovery pair.

    The selected first-stage instructions are preserved. Preparation roles and
    maintenance tables are rebuilt for the selected OS, rather than combining
    an old stock installer with an unrelated player update.
    """
    from tools.studio.build import build
    from tools.studio.nano4_bootstrap import build as build_maintenance
    from tools.studio.nano4_recovery_template import create as recovery_template
    from tools.link.nano4_recovery_installation import inspect as installation_info
    from tools.studio.nano4_initial_quarantine import admission_mode

    source = initial.load(template_package)
    if source['manifest']['format'] != initial.FORMAT:
        raise ValueError('Select the complete stock installation template with commissioning support')
    fallback, fallback_image = load_recovery(fallback_directory)
    report = json.loads(Path(os_build_report).read_text(encoding='utf-8'))
    if (report.get('profile') != 'release' or report.get('kind') != 'os' or
            report.get('target_id') != 'nano4g-n58s' or
            report.get('bringup_only') is not True or
            report.get('native_storage_candidate') is not True or
            report.get('native_link_candidate') is not True):
        raise ValueError('Select a verified native Nano User OS build; switch to Developer after installation')
    image = initial._read(ROOT/report['artifacts']['los'], 0x400000)
    manifest = dict(format=update.FORMAT, target_id='nano4g-n58s',
        development_only=True, hardware_qualified=False, ordinary_installation=False,
        bytes=len(image), build_id=report['build_id'], sha256=report['native_link_image_sha256'], profile=report['profile'])
    _, pair = update._validate(manifest, image)
    if (pair is None or pair['fallback_sha256'] != fallback['sha256'] or
            pair.get('apple_restoration_supported') is not True or
            image.count(update.RELOCATION_FEATURE) != 1):
        raise ValueError('The User OS needs this exact fallback, Apple restoration and recovery-file repair')
    if admission_mode(fallback_image) != 'verified-remap-only':
        raise ValueError('Stock setup requires the verified-remap preparation policy')
    work, output = Path(work).resolve(), Path(output).resolve()
    if work.exists() or output.exists() or output.is_symlink():
        raise ValueError('Choose new work and output paths; preserve previous candidates and receipts')
    if output.is_relative_to(work):
        raise ValueError('Keep the output ZIP outside the temporary build inputs')
    work.mkdir(parents=True)
    files = source['files']
    original = work/'original'
    for name, data in files.items():
        path = original/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    fresh = work/'template'
    chosen_files=files
    if first_stage_template is not None:
        # A maintainer may deliberately select a newer startup executable.
        # Authenticate it through the normal image readers, then rebuild all
        # preparation/maintenance bindings.
        from tools.link.nano4_monitor import _artifacts
        from tools.link.nano4_dfu import _candidate_image
        template=Path(first_stage_template)
        loader_report,loader_code=_artifacts(template/'loader')
        _candidate_image(template/'loader',template/'stage')
        offset=loader_report['installation']['offset_in_monitor']
        info=installation_info(loader_code[offset:offset+256],require_bound=False)
        if (info['bound'] or not info['development'] or info['recovery_sha256']!=fallback['sha256'] or
                info['apple_sha256']!=source['identity']['installation']['apple_sha256']):
            raise ValueError('Select a new unbound startup template with this exact Recovery and Apple image')
        chosen_files=dict(files)
        for name in files:
            if name.startswith(('loader/','stage/')):
                chosen_files[name]=initial._read(template/name,0x400000)
    if first_stage_template is not None or source['identity']['installation']['recovery_sha256'] == fallback['sha256']:
        for name, data in chosen_files.items():
            if name.startswith(('loader/', 'stage/')):
                path = fresh/name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
    else:
        recovery_template(template_package, fallback_directory, fresh)
    selected = dict(files)
    for name in files:
        if name.startswith(('loader/', 'stage/')):
            selected[name] = (fresh/name).read_bytes()
    selected_loader=selected['loader/monitor.bin']
    selected_loader_report=initial.prebuilt._json(selected['loader/monitor.json'])
    selected['os/OS0.LOS'] = image
    probe_id = bytes.fromhex('12'*32)
    bound = maintenance._bound(selected, probe_id)
    bound_dir = work/'bound'
    for name, data in selected.items():
        if name.startswith(('loader/', 'stage/')):
            path = bound_dir/name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
    for name, data in (('loader/monitor.bin', bound['loader']),
            ('loader/monitor.json', initial.prebuilt._dump(bound['loader_report'])),
            ('stage/monitor.img1', bound['image']), ('stage/monitor.packed', bound['packed']),
            ('stage/image.json', initial.prebuilt._dump(bound['image_report']))):
        path = bound_dir/name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    os_path = work/'OS.LOS'
    os_path.write_bytes(image)
    _save(work/'OS-build.json', dict(report, artifacts=dict(report['artifacts'], los=str(os_path))))
    _save(os_path.with_suffix('.json'), report)
    for role in ('inspect', 'initialize', 'commission'):
        progress('Building Nano installation role: '+role)
        result = build('release', 'nano4g-n58s', verify=True, bringup=True,
            root_prepare_package=(bound_dir/'loader', bound_dir/'stage',
                original/'previous', original/'apple/boot.img1'), root_initial_os=os_path,
            initial_verified_remap_candidate=True, root_program_candidate=role=='initialize',
            initial_relocation_plan_candidate=role=='commission', initial_commission_candidate=role=='commission')
        result['artifacts'] = {key:str((ROOT/value).resolve()) for key,value in result['artifacts'].items()}
        _save(work/(role+'-build.json'), result)
    loader = bound['loader_report']
    at = loader['installation']['offset_in_monitor']
    installation = installation_info(bound['loader'][at:at+256])
    root = bytearray(files['maintenance/initial/prototype-root.bin'])
    root[168:304] = (struct.pack('<2I',len(image),0) + bytes.fromhex(report['build_id']) +
        bytes(32) + hashlib.sha256(image).digest() + bytes(32))
    root[336:368] = hashlib.sha256(bound['image']).digest()
    root[788:820] = probe_id
    struct.pack_into('<I',root,936,installation['recovery_bytes'])
    root[940:972] = bytes.fromhex(installation['recovery_build'])
    root[972:1004] = bytes.fromhex(installation['recovery_sha256'])
    root[820:852] = hashlib.sha256(b'LNN4SEM4'+root[20:28]+root[32:368]+root[400:720]+
        root[724:740]+root[788:820]+root[852:1004]+root[1004:1016]).digest()
    struct.pack_into('<I',root,1020,zlib.crc32(root[:1020]))
    root = bytes(root)
    maintenance._root(selected,bound,root)
    root_path = work/'prototype-root.bin'
    root_path.write_bytes(root)
    progress('Building Nano full-page inspection and secondary maintenance roles')
    inspector_dir = work/'inspection'
    build_maintenance(inspector_dir, raw_readout_candidate=True)
    inspector_code = (inspector_dir/'monitor.bin').read_bytes()
    from tools.link.nano4_native_os import _entry
    from tools.studio.nano4_ram_entry import template as entry_template
    entry_dir = work/'ram-entry'
    entry = _entry(image[128:], entry_dir, inspector_code, bindable=True)
    _save(entry_dir/'entry.json', entry_template(entry, inspector_code))
    for role, flags in (('prefix', dict(boot_prefix_prepare=True)),
            ('backup', dict(boot_backup=True)), ('restored', dict(boot_restored_cleanup=True))):
        build_maintenance(work/('maintenance-'+role), raw_readout_candidate=True, **flags)
    progress('Building Nano installation maintenance role')
    build_maintenance(work/'maintenance-build', raw_readout_candidate=True, boot_install=True, boot_prefix_restore=True,
        first_stage_directory=bound_dir/'stage', guarded_previous_directory=original/'previous',
        closed_root_record=root_path, closed_root_initial_os=os_path)
    maintenance.create(work/'maintenance-build',selected,probe_id,root,work/'maintenance')
    container = bytearray(files['inspection/monitor.dfu'])
    container[0x50:0x50+len(files['inspection/monitor.bin'])] = bytes(len(files['inspection/monitor.bin']))
    container[0x1fffa:0x1fffe] = b'RDDA'
    container_path = work/'inspection-container.bin'
    container_path.write_bytes(container)
    output.parent.mkdir(parents=True,exist_ok=True)
    result = initial.create(fresh/'loader',fresh/'stage',work/'OS-build.json',
        original/'apple/boot.img1',work/'inspect-build.json',work/'initialize-build.json',
        inspector_dir,entry_dir,container_path,output,
        previous_stage=original/'previous',initial_maintenance=work/'maintenance',
        prefix_maintenance=work/'maintenance-prefix',stock_backup=work/'maintenance-backup',
        restored_cleanup=work/'maintenance-restored',commission_report=work/'commission-build.json')
    package = initial.load(output,expected_sha256=result['sha256'])
    # Exercise compiler-free binding, independently of the builder's prototype.
    initial.bind(package,hashlib.sha256(b'Linnet stock installation package check').digest())
    loader_before = selected_loader_report
    before_at = loader_before['installation']['offset_in_monitor']
    after_loader = package['files']['loader/monitor.bin']
    if (before_at != at or selected_loader[:at]+selected_loader[at+256:] !=
            after_loader[:at]+after_loader[at+256:]):
        raise ValueError('Stock installer changed the selected first-stage instructions')
    receipt = dict(package_sha256=result['sha256'],build_id=report['build_id'],
        image_sha256=manifest['sha256'],recovery=pair,template_sha256=source['sha256'],
        first_stage_executable_changed=False,selected_new_first_stage=first_stage_template is not None,
        selected_first_stage_build_id=selected_loader_report['build_id'],full_page_staged_readout=True,device_access=False,hardware_qualified=False,
        formats_disk=False,deletes_media=False,output=str(output))
    _save(work/'receipt.json',receipt)
    return receipt
