"""Bind a validated prebuilt Nano first stage without a compiler or device I/O.

The caller must validate the package and embedded runtime/recovery first. Only
the installation id/descriptor CRC change. This does not admit a maintenance
payload, enable ordinary setup or authorize flash writes.
"""
import copy
import hashlib

from tools.link.nano4_installation import bind, inspect as inspect_binding

def _operations(format):
    if format=='linnet-n58-installation-v1':return bind,inspect_binding
    if format=='linnet-n58-recovery-installation-v2':
        from tools.link.nano4_recovery_installation import bind as recovery_bind,inspect
        return recovery_bind,inspect
    raise ValueError('Unsupported prebuilt binding format')


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def canonicalize_first_stage(report, image, packed):
    """Recover/check the exact unbound template; no mutation or compiler."""
    if not isinstance(report,dict) or not isinstance(image,bytes) or not isinstance(packed,bytes):
        raise ValueError('Invalid bound first-stage input')
    binding=report.get('installation_binding')
    if not isinstance(binding,dict) or binding.get('bytes')!=256:
        raise ValueError('Missing prebuilt binding provenance')
    bind_record,inspect_record=_operations(binding.get('format'))
    offset=binding.get('offset_in_image')
    if (type(offset) is not int or offset!=binding.get('offset_in_packed') or offset<0 or
            offset>len(image)-256 or offset>len(packed)-256 or
            image[offset:offset+256]!=packed[offset:offset+256]):
        raise ValueError('Invalid prebuilt binding position')
    try:template=bytes.fromhex(binding.get('template_descriptor',''))
    except (TypeError,ValueError) as exc:raise ValueError('Invalid prebuilt binding template') from exc
    template_info=inspect_record(template,require_bound=False)
    bound=image[offset:offset+256];bound_info=inspect_record(bound)
    if (template_info['bound'] or not template_info['development'] or
            bound_info['installation_id']!=binding.get('installation_id') or
            _sha(bound)!=binding.get('descriptor_sha256') or
            bind_record(template,bytes.fromhex(bound_info['installation_id']))!=bound):
        raise ValueError('Bound image changes immutable descriptor fields')
    original_image=image[:offset]+template+image[offset+256:]
    original_packed=packed[:offset]+template+packed[offset+256:]
    if (_sha(original_image)!=binding.get('template_image_sha256') or
            _sha(original_packed)!=binding.get('template_packed_sha256') or
            _sha(original_image.ljust(128*1536,b'\0'))!=binding.get('template_block_sha256')):
        raise ValueError('Bound image changes its pinned prebuilt code')
    return original_image,original_packed


def bind_first_stage(loader_report, loader, image_report, image, packed, installation_id):
    if (not isinstance(loader_report, dict) or not isinstance(image_report, dict) or
            not all(isinstance(value, bytes) for value in (loader, image, packed)) or
            loader_report.get('format') != 'linnet-n58-sram-monitor-v1' or
            loader_report.get('target_id') != 'nano4g-n58s' or
            loader_report.get('entry_address') != 0x22000050 or
            loader_report.get('persistent_write_commands') is not False or
            loader_report.get('bytes') != len(loader) or _sha(loader) != loader_report.get('sha256') or
            not 32 <= len(loader) <= 0xffb0 or
            'prebuilt-installation-binding' not in loader_report.get('capabilities', [])):
        raise ValueError('Invalid prebuilt first-stage loader')
    binding = loader_report.get('installation')
    runtime = loader_report.get('embedded_runtime')
    guarded=loader_report.get('guarded_recovery_source') is True
    expected_format='linnet-n58-recovery-installation-v2' if guarded else 'linnet-n58-installation-v1'
    if (not isinstance(binding, dict) or not isinstance(runtime, dict) or
            binding.get('format') != expected_format or binding.get('bound') is not False or
            binding.get('bytes') != 256 or
            type(binding.get('offset_in_monitor')) is not int or
            not 0 <= binding['offset_in_monitor'] <= len(loader) - 256 or
            binding['offset_in_monitor'] & 3):
        raise ValueError('Invalid prebuilt binding extent')
    at = binding['offset_in_monitor']
    record = loader[at:at + 256]
    bind_record,inspect_record=_operations(expected_format)
    info = inspect_record(record, require_bound=False)
    if (info['sha256'] != binding.get('sha256') or info['bound'] != binding.get('bound') or
            (not guarded and (info['boot_build'] != runtime.get('build_id') or info['boot_sha256'] != runtime.get('sha256'))) or
            info['bound'] or not info['development']):
        raise ValueError('Binding differs from its pinned development runtime')
    if guarded:
        recovery=loader_report.get('recovery_image')
        if (loader_report.get('unconditional_Apple_fallback') is not False or
                loader_report.get('return_entry_argument')!=0x32524e4c or
                image_report.get('guarded_recovery_source') is not True or
                not isinstance(recovery,dict) or recovery.get('role')!='recovery-only' or
                recovery.get('build_id')!=info['recovery_build'] or recovery.get('sha256')!=info['recovery_sha256'] or
                recovery.get('bytes')!=info['recovery_bytes']):
            raise ValueError('INS2 differs from the explicitly guarded immutable recovery image')
    if (image_report.get('format') != 'linnet-n58-readonly-image-candidate-v1' or
            image_report.get('target_id') != 'nano4g-n58s' or
            image_report.get('persistent_write_commands') is not False or
            image_report.get('installation_authorized') is not False or
            image_report.get('monitor_build_id') != loader_report.get('build_id') or
            image_report.get('boot_monitor_build_id') != runtime.get('build_id') or
            image_report.get('bytes') != len(image) or len(image) != 0x600 + 0x1c000 + 128 + 702 or
            image_report.get('packed_bytes') != len(packed) or not 32 <= len(packed) <= 0xffb0 or
            _sha(image) != image_report.get('sha256') or _sha(packed) != image_report.get('packed_sha256') or
            _sha(image.ljust(128 * 1536, b'\0')) != image_report.get('boot_block_logical_sha256') or
            _sha(image[:64]) != 'af7f2dcb547bc2b23021023c706a2b092cd5736e34bf7f867fe323fb2af98f65'):
        raise ValueError('Invalid prebuilt first-stage image')
    prefix, certificate = image_report.get('prefix_bytes'), image_report.get('certificate_offset')
    if (type(prefix) is not int or type(certificate) is not int or not 0x620 <= prefix < certificate or
            certificate != 0x1c680 or image_report.get('certificate_bytes') != 702 or
            len(packed) != prefix + 702 or packed[:prefix].ljust(certificate, b'\0') + packed[prefix:] != image):
        raise ValueError('Packed image differs from its complete prebuilt image')
    start = image.find(loader)
    if (start < 0 or start != image.rfind(loader) or start != packed.find(loader) or
            start != packed.rfind(loader) or start + len(loader) > prefix):
        raise ValueError('The prebuilt loader is not uniquely contained in the image prefix')
    bound = bind_record(record, installation_id)
    new_loader = loader[:at] + bound + loader[at + 256:]
    offset = start + at
    new_image = image[:offset] + bound + image[offset + 256:]
    new_packed = packed[:offset] + bound + packed[offset + 256:]
    result_loader, result_image = copy.deepcopy(loader_report), copy.deepcopy(image_report)
    result_loader['sha256'] = _sha(new_loader)
    result_loader['installation'].update(bound=True, sha256=_sha(bound), installation_id=installation_id.hex())
    result_image.update(sha256=_sha(new_image), packed_sha256=_sha(new_packed),
                        boot_block_logical_sha256=_sha(new_image.ljust(128 * 1536, b'\0')))
    result_image['installation_binding'] = dict(format=expected_format, bytes=256,
        offset_in_image=offset, offset_in_packed=offset, installation_id=installation_id.hex(),
        descriptor_sha256=_sha(bound), template_descriptor=record.hex(),
        template_image_sha256=image_report.get('sha256'), template_packed_sha256=image_report.get('packed_sha256'),
        template_block_sha256=image_report.get('boot_block_logical_sha256'))
    return dict(loader=new_loader, image=new_image, packed=new_packed,
                loader_report=result_loader, image_report=result_image)
