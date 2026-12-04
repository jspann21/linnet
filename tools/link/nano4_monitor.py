"""Windows host for Linnet's Nano 4G RAM monitors; no persistent writes."""
import argparse
import hashlib
import json
from pathlib import Path
import secrets
import struct
import time
import tomllib
import zlib

from tools.link.apple_dfu import AppleDFU, interfaces
from tools.studio.targets import ROOT

PID = 0x1225
ENTRY = 0x22000050
RAW_READOUT_ABI = b'LNN4RDB1' + struct.pack('<2I', 1, 4352)
_raw_readout_builds = {}


def register_readout(report, code):
    """Select read size only from a complete, hash-verified local artifact.

    No unsupported request is probed on legacy monitors. The subsequent live
    challenge must match this exact build before larger reads are enabled.
    """
    if (not isinstance(code, bytes) or report.get('bytes') != len(code) or
            report.get('sha256') != hashlib.sha256(code).hexdigest() or
            not isinstance(report.get('build_id'), str) or len(report['build_id']) != 64):
        raise ValueError('Raw readout capability requires the exact monitor artifact')
    count = code.count(RAW_READOUT_ABI)
    if count > 1:
        raise ValueError('Ambiguous full-page monitor readout capability')
    _raw_readout_builds[report['build_id']] = 4352 if count else 64


def _nand_reference(chip_id):
    table = tomllib.loads((ROOT / 'targets/nano4g-n58s/nand.toml').read_text(encoding='utf-8'))
    rows = [row for row in table['chips'] if chip_id.upper().startswith(row['id_prefix'])]
    if len(rows) != 1:
        return None
    return dict(**rows[0], page_bytes=table['page_bytes'], pages_per_block=table['pages_per_block'],
                reference_only=True, write_qualified=False)


def _output(path):
    path = Path(path).resolve()
    if not path.is_relative_to((ROOT / 'out').resolve()):
        from tools.studio.nano4_setup_cache import transaction_output
        return transaction_output(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def _artifacts(directory, *, sdram=False):
    directory = Path(directory)
    manifest = directory / 'monitor.json'
    if manifest.is_symlink() or not 1 <= manifest.stat().st_size <= 65536:
        raise ValueError('Invalid Nano monitor manifest')
    report = json.loads(manifest.read_text(encoding='utf-8'))
    expected_format = 'linnet-n58-sdram-monitor-v1' if sdram else 'linnet-n58-sram-monitor-v1'
    entry = 0x08000000 if sdram else ENTRY
    if (report.get('format') != expected_format or
            report.get('target_id') != 'nano4g-n58s' or report.get('entry_address') != entry or
            report.get('persistent_write_commands') is not False or
            type(report.get('bytes')) is not int or not 32 <= report['bytes'] <= 0xffb0 or
            len(bytes.fromhex(report.get('build_id', ''))) != 32):
        raise ValueError('Invalid Nano monitor identity or bounds')
    if sdram and (report.get('resident_window_bytes') != 65536 or report.get('stack_region') != 'sram'):
        raise ValueError('Invalid Nano SDRAM runtime reservation')
    if report.get('guarded_recovery_runtime') is True and (
            not sdram or report.get('development_only') is not True or report.get('recovery_only') is not True or
            report.get('usb_server') is not False or report.get('durable_boot_state') is not False or
            report.get('image_execution_enabled') is not True or
            report.get('image_stage_address')!=0x08800000 or report.get('image_stage_bytes')!=0x00400000 or
            report.get('ecc_workspace_address')!=0x08010000 or report.get('ecc_workspace_bytes')!=65536 or
            report.get('volume_workspace_address')!=0x08020000 or report.get('volume_workspace_bytes')!=131072 or
            report.get('filesystem_workspace_address')!=0x08040000 or report.get('filesystem_workspace_bytes')!=65536 or
            report.get('protected_memory_bytes')!=327680 or
            set(report.get('capabilities',[]))!=({'guarded-root4-before-fat','exact-INS2-recovery-only-entry',
                'automatic-readonly-fat32','compact-bch-workspace-tables'} |
                ({'guarded-startup-display-v1'} if report.get('guarded_startup_display') is True else set()))):
        raise ValueError('Invalid isolated Root4 recovery loader policy or reservations')
    if report.get('guarded_startup_display') is True and (
            report.get('guarded_recovery_runtime') is not True or report.get('direct_linnet_startup') is not True or
            report.get('guarded_readonly_fat') is not True or report.get('startup_instruction_cache') not in (None,'owned-instruction-only') or
            report.get('display_workspace_address')!=0x08600000 or report.get('display_workspace_bytes')!=3840):
        raise ValueError('Invalid guarded startup display policy or reservation')
    if 'compact-bch-workspace-tables' in report.get('capabilities', []) and (
            not sdram or report.get('ecc_workspace_address') != 0x08010000 or
            report.get('ecc_workspace_bytes') != 65536):
        raise ValueError('Invalid compact BCH workspace reservation')
    if 'native-readonly-image-prepare' in report.get('capabilities', []) and (
            not sdram or 'automatic-readonly-fat32' not in report['capabilities'] or
            report.get('image_stage_address') != 0x08800000 or
            report.get('image_stage_bytes') != 0x00400000 or
            report.get('image_execution_enabled') is not False):
        raise ValueError('Invalid native image staging reservation or execution policy')
    if 'native-display-presentation' in report.get('capabilities', []) and (
            not sdram or 'native-panel-admission' not in report['capabilities'] or
            report.get('display_workspace_address') != 0x08600000 or
            report.get('display_workspace_bytes') != 0x00050000):
        raise ValueError('Invalid native display working-memory reservation')
    if 'boot-stage-trace' in report.get('capabilities', []) and (
            report.get('boot_trace_address') != 0x2202d000 or report.get('boot_trace_bytes') != 256):
        raise ValueError('Invalid Nano startup trace reservation')
    if 'native-readonly-development-boot' in report.get('capabilities', []) and (
            not sdram or report.get('development_only') is not True or
            report.get('development_image_execution_enabled') is not True or
            report.get('durable_boot_state') is not False or
            report.get('image_stage_address') != 0x08800000 or report.get('image_stage_bytes') != 0x00400000):
        raise ValueError('Invalid private native development boot policy')
    if sdram and any(c in report.get('capabilities', []) for c in
                     ('read-corrected-nand-metadata', 'native-readonly-volume','native-readonly-development-boot')):
        protected = (327680 if 'automatic-readonly-fat32' in report['capabilities'] else
                     262144 if 'native-readonly-volume' in report['capabilities'] else 131072)
        if (report.get('ecc_workspace_address') != 0x08010000 or
                report.get('ecc_workspace_bytes') != 65536 or report.get('protected_memory_bytes') != protected):
            raise ValueError('Invalid Nano ECC working-memory reservation')
        if any(c in report['capabilities'] for c in ('native-readonly-volume','native-readonly-development-boot')) and (
                report.get('volume_workspace_address') != 0x08020000 or report.get('volume_workspace_bytes') != 131072):
            raise ValueError('Invalid Nano volume working-memory reservation')
        if 'automatic-readonly-fat32' in report['capabilities'] and (
                report.get('filesystem_workspace_address') != 0x08040000 or
                report.get('filesystem_workspace_bytes') != 65536):
            raise ValueError('Invalid Nano filesystem working-memory reservation')
    binary = directory / 'monitor.bin'
    if binary.is_symlink() or binary.stat().st_size != report['bytes']:
        raise ValueError('Invalid Nano monitor binary')
    code = binary.read_bytes()
    if hashlib.sha256(code).hexdigest() != report['sha256']:
        raise ValueError('Nano monitor binary hash mismatch')
    register_readout(report, code)
    return report, code


def _runtime_artifacts(directory):
    """Accept RAM diagnostics; initial DFU/first-stage loaders stay SRAM-only."""
    try:
        return _artifacts(directory)
    except ValueError:
        report,code=_artifacts(directory,sdram=True)
        if report.get('guarded_recovery_runtime') is True:
            raise ValueError('The isolated guarded loader requires its SRAM source arguments; it is not an interactive monitor')
        return report,code


def _boot_artifacts(directory):
    """Validate a SRAM image and the exact runtime it launches, if embedded."""
    report, code = _artifacts(directory)
    embedded = report.get('embedded_runtime')
    if embedded is None:
        if ('embedded-sdram-runtime' in report.get('capabilities', []) or
                report.get('embedded_apple') is not None):
            raise ValueError('Embedded runtime metadata is missing')
        return report, code
    child = Path(directory) / 'runtime'
    if not isinstance(embedded, dict) or child.is_symlink():
        raise ValueError('Invalid embedded runtime directory or metadata')
    runtime, binary = _artifacts(child, sdram=True)
    padded = binary + bytes((-len(binary)) % 4)
    offset = embedded.get('offset_in_monitor')
    storage = embedded.get('storage')
    stored = padded
    if storage is not None:
        from tools.link.nano4_packed import unpack, FORMAT, LIMIT
        if (not isinstance(storage, dict) or set(storage) != {'format', 'bytes', 'sha256', 'crc32'} or
                storage['format'] != FORMAT or type(storage['bytes']) is not int or
                not 1 <= storage['bytes'] <= LIMIT or type(offset) is not int or offset & 3 or
                not 0 <= offset <= len(code) - storage['bytes'] or
                'bounded-runtime-unpack' not in report.get('capabilities', [])):
            raise ValueError('Invalid packed runtime storage contract')
        stored = code[offset:offset + storage['bytes']]
        if (hashlib.sha256(stored).hexdigest() != storage['sha256'] or
                f'{zlib.crc32(stored):08x}' != storage['crc32'] or unpack(stored, len(padded)) != padded):
            raise ValueError('Packed runtime differs from its exact expanded artifact')
    elif 'bounded-runtime-unpack' in report.get('capabilities', []):
        raise ValueError('Packed runtime storage metadata is missing')
    if ('embedded-sdram-runtime' not in report.get('capabilities', []) or
            type(offset) is not int or offset & 3 or not 0 <= offset <= len(code) - len(stored) or
            code[offset:offset + len(stored)] != stored or
            any(embedded.get(key) != runtime[key] for key in ('build_id', 'sha256', 'bytes')) or
            embedded.get('padded_bytes') != len(padded) or
            embedded.get('crc32') != f'{zlib.crc32(padded):08x}' or
            embedded.get('manifest_sha256') != hashlib.sha256((child / 'monitor.json').read_bytes()).hexdigest() or
            runtime.get('sdram_profile') != 'n58-32mib-apple-104' or
            ('read-resident-code' not in runtime.get('capabilities', []) and
             runtime.get('guarded_recovery_runtime') is not True)):
        raise ValueError('Embedded runtime differs from its SRAM image or manifest')
    apple = report.get('embedded_apple')
    if apple is not None:
        from tools.link.nano4_recovery import _payload
        child = Path(directory) / 'apple'
        if not isinstance(apple, dict) or child.is_symlink():
            raise ValueError('Invalid embedded Apple directory or metadata')
        recovery, apple_binary = _payload(child)
        padded = apple_binary + bytes((-len(apple_binary)) % 4)
        offset = apple.get('offset_in_monitor')
        stored=padded;storage=apple.get('storage')
        if storage is not None:
            from tools.link.nano4_packed import unpack,FORMAT,LIMIT
            if (report.get('guarded_recovery_source') is not True or not isinstance(storage,dict) or
                    set(storage)!={'format','bytes','sha256','crc32'} or storage['format']!=FORMAT or
                    type(storage['bytes']) is not int or not 1<=storage['bytes']<=LIMIT or
                    type(offset) is not int or offset&3 or not 0<=offset<=len(code)-storage['bytes']):
                raise ValueError('Invalid bounded Apple storage contract')
            stored=code[offset:offset+storage['bytes']]
            if (hashlib.sha256(stored).hexdigest()!=storage['sha256'] or
                    f'{zlib.crc32(stored):08x}'!=storage['crc32'] or unpack(stored,len(padded))!=padded):
                raise ValueError('Packed Apple bytes differ from the exact recovery payload')
        if ('hold-switch-apple-boot' not in report.get('capabilities', []) or
                recovery.get('automatic_apple_entry') is not True or
                type(offset) is not int or offset & 3 or not 0 <= offset <= len(code) - len(stored) or
                code[offset:offset + len(stored)] != stored or
                any(apple.get(key) != recovery[key] for key in ('build_id', 'sha256', 'bytes')) or
                apple.get('padded_bytes') != len(padded) or
                apple.get('crc32') != f'{zlib.crc32(padded):08x}' or
                apple.get('manifest_sha256') != hashlib.sha256((child / 'monitor.json').read_bytes()).hexdigest()):
            raise ValueError('Embedded Apple payload differs from its SRAM image or manifest')
    elif 'hold-switch-apple-boot' in report.get('capabilities', []):
        raise ValueError('Embedded Apple metadata is missing')
    binding = report.get('installation')
    if binding is not None:
        guarded=report.get('guarded_recovery_source') is True
        if guarded:
            from tools.link.nano4_recovery_installation import inspect as inspect_installation
        else:
            from tools.link.nano4_installation import inspect as inspect_installation
        if (not isinstance(binding, dict) or binding.get('format')!=(
                'linnet-n58-recovery-installation-v2' if guarded else 'linnet-n58-installation-v1') or
                binding.get('bytes')!=256 or type(binding.get('offset_in_monitor')) is not int or
                binding['offset_in_monitor']&3 or not 0<=binding['offset_in_monitor']<=len(code)-256 or
                type(binding.get('bound')) is not bool or
                'prebuilt-installation-binding' not in report.get('capabilities', []) or apple is None):
            raise ValueError('Invalid prebuilt installation binding')
        data=code[binding['offset_in_monitor']:binding['offset_in_monitor']+256]
        identity=inspect_installation(data,require_bound=binding['bound'])
        if (identity['sha256']!=binding.get('sha256') or identity['bound']!=binding['bound'] or
                (not guarded and (identity['boot_build']!=runtime['build_id'] or identity['boot_sha256']!=runtime['sha256'])) or
                identity['apple_sha256']!=recovery['apple_image_sha256'] or not identity['development']):
            raise ValueError('Installation binding differs from the prebuilt runtime/recovery')
        if guarded:
            from tools.studio.nano4_recovery_package import load as load_recovery
            from tools.link.nano4_recovery_installation import validate_image
            rmeta,rimage=load_recovery(Path(directory)/'recovery')
            if (runtime.get('guarded_recovery_runtime') is not True or
                    report.get('unconditional_Apple_fallback') is not False or
                    report.get('return_entry_argument')!=0x32524e4c or
                    report.get('recovery_image')!={key:rmeta[key] for key in ('build_id','bytes','sha256','role')} or
                    rmeta['build_id']!=identity['recovery_build']):
                raise ValueError('Guarded source differs from the recovery package or entry contract')
            # Unbound templates have the same immutable policy but cannot yet
            # authorize entry. A temporary id only checks their image binding.
            from tools.link.nano4_recovery_installation import bind
            validate_image(data if identity['bound'] else bind(data,bytes([1])*32),rimage)
        if ((identity['bound'] and binding.get('installation_id')!=identity['installation_id']) or
                ('installation_id' in binding and binding['installation_id']!=identity['installation_id'])):
            raise ValueError('Installation identity metadata differs from the descriptor')
    elif 'prebuilt-installation-binding' in report.get('capabilities', []):
        raise ValueError('Prebuilt installation binding metadata is missing')
    if report.get('guarded_recovery_source') is True and binding is None:
        raise ValueError('Guarded source requires the exact INS2 binding')
    return runtime, binary


def execution_location(device):
    raw = device.control(0xc0, 0x7d, length=64)
    if raw[:8] != b'LNN4EXE1':
        raise RuntimeError('Unexpected native execution-location response')
    pc, sp, response, setup, stage, control = struct.unpack_from('<6I', raw, 8)
    return dict(pc=f'{pc:08x}', sp=f'{sp:08x}', response=f'{response:08x}',
                setup=f'{setup:08x}', staging=f'{stage:08x}', sctlr=f'{control:08x}',
                instruction_cache_enabled=bool(control & 0x1000), data_cache_enabled=bool(control & 4),
                mmu_enabled=bool(control & 1))


def hello(device, expected_build):
    challenge = secrets.randbits(32)
    raw = device.control(0xc0, 0x50, value=challenge & 0xffff, index=challenge >> 16, length=64)
    if (raw[:8] != b'LNN4MON1' or struct.unpack_from('<II', raw, 8) != (1, 1285) or
            struct.unpack_from('<I', raw, 20)[0] != challenge or raw[24:56].hex() != expected_build):
        raise RuntimeError('Nano monitor identity, build, or challenge mismatch')
    cpuid = struct.unpack_from('<I', raw, 16)[0]
    if cpuid & 0xff0ffff0 != 0x410fb760:
        raise RuntimeError('Unexpected CPU identity for the Nano 4G monitor')
    device._nano_raw_readout_bytes = _raw_readout_builds.get(expected_build, 64)
    return dict(target_id='nano4g-n58s', build_id=expected_build, cpuid=f'{cpuid:08x}',
                challenge_verified=True, requests=struct.unpack_from('<I', raw, 56)[0],
                usb_resets=struct.unpack_from('<I', raw, 60)[0])


def connect(expected_build):
    rows = interfaces(pids=(PID,))
    if len(rows) != 1:
        raise RuntimeError('Expected exactly one Nano 4G monitor')
    try:
        device = AppleDFU(rows[0]['path'], pids=(PID,))
    except ValueError as error:
        if str(error) != 'Select a currently enumerated Apple DFU interface':
            raise
        # The handoff can remove the interface between these two enumerations.
        # Preserve selection validation; let bounded USB observers retry it.
        raise OSError('Nano USB interface changed during enumeration') from error
    try:
        descriptor = device.control(0x80, 6, value=0x100, length=18, timeout_ms=1000)
        if descriptor[8:12] != bytes.fromhex('ac052512'):
            raise RuntimeError('Nano USB identity changed')
        if descriptor[12:14] == bytes.fromhex('0113'):
            raise RuntimeError('The native Linnet kernel is running; use its OS transport or verified SRAM return')
        if descriptor[12:14] != bytes.fromhex('0112') or descriptor[16]:
            raise RuntimeError('The iPod is not running the Linnet recovery monitor')
        return device, hello(device, expected_build)
    except Exception:
        device.close()
        raise


def upload(device, payload):
    if not 1 <= len(payload) <= 0xffb0:
        raise ValueError('Payload exceeds the monitor SRAM staging window')
    device.control(0x40, 0x54, value=len(payload))
    batch = getattr(device, 'write_monitor_words', None)
    if callable(batch):
        for offset in range(0, len(payload), 4096):
            batch(payload[offset:offset+4096], 10)
    else:
        for offset in range(0, len(payload), 4):
            word = int.from_bytes(payload[offset:offset + 4], 'little')
            device.control(0x40, 0x5a, value=word & 0xffff, index=word >> 16)
    if read_staged(device, 0, len(payload)) != payload:
        raise RuntimeError('SRAM upload readback mismatch')


def identify_nand(directory, output):
    report, _ = _runtime_artifacts(directory)
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new NAND diagnostic output')
    device, identity = connect(report['build_id'])
    with device:
        first = device.control(0xc0, 0x58, length=64, timeout_ms=10000)
        second = device.control(0xc0, 0x58, length=64, timeout_ms=10000)
        if first != second:
            raise RuntimeError('Independent NAND identification reads differ')
        banks = [dict(bank=n, status=struct.unpack_from('<I', first, n * 16)[0],
                      id=first[n * 16 + 4:n * 16 + 16].hex()) for n in range(4)]
        for bank in banks:
            bank['reference'] = _nand_reference(bank['id']) if bank['status'] == 0 else None
        result = dict(format='linnet-n58-nand-identification-v1', identity=identity,
                      banks=banks, independent_reads_match=True, persistent_writes=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    return result


def identify_lcd(directory, output, *, snapshot_only=False, command=4):
    if command != 4 and (snapshot_only or command not in range(0x0a, 0x10)):
        raise ValueError('Only LCD identity and DCS status reads are admitted')
    report, _ = _runtime_artifacts(directory)
    capability = 'read-lcd-identity' if command == 4 else 'read-lcd-status'
    if capability not in report.get('capabilities', []):
        raise ValueError('This monitor build has no LCD identity probe')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new LCD diagnostic output')
    table = tomllib.loads((ROOT / 'targets/nano4g-n58s/panels.toml').read_text(encoding='utf-8'))
    device, identity = connect(report['build_id'])
    with device:
        readings = []
        for _ in range(2):
            raw = device.control(0xc0, 0x70 if command == 4 else 0x73,
                                 value=(0 if snapshot_only else 1) if command == 4 else command,
                                 length=64, timeout_ms=10000)
            if raw[:8] != b'LNN4LCD1':
                raise RuntimeError('Unexpected LCD probe response')
            readings.append(dict(status=struct.unpack_from('<I', raw, 8)[0],
                                 gates0=f'{struct.unpack_from("<I", raw, 12)[0]:08x}',
                                 gates4=f'{struct.unpack_from("<I", raw, 16)[0]:08x}',
                                 clock=f'{struct.unpack_from("<I", raw, 20)[0]:08x}',
                                 controller=f'{struct.unpack_from("<I", raw, 24)[0]:08x}',
                                 status_before=f'{struct.unpack_from("<I", raw, 28)[0]:08x}',
                                 id=raw[32:36].hex(), status_after=f'{struct.unpack_from("<I", raw, 36)[0]:08x}',
                                 restored_mask=struct.unpack_from('<I', raw, 40)[0],
                                 pin_modes_before=[f'{n:08x}' for n in struct.unpack_from('<2I', raw, 44)],
                                 pin_groups=list(struct.unpack_from('<2I', raw, 56)),
                                 required_restore_mask=struct.unpack_from('<I', raw, 52)[0] or 15))
    panel = None
    matching = readings[0]['id'] == readings[1]['id']
    complete = all(r['status'] == 1 and r['restored_mask'] == r['required_restore_mask'] for r in readings)
    if command == 4 and not snapshot_only and complete and matching:
        chip = bytes.fromhex(readings[0]['id'])
        if chip[table['family_byte_index']] == table['family_byte_value']:
            matches = [p for p in table['panels'] if p['variant_byte'] == chip[table['variant_byte_index']]]
            if len(matches) == 1:
                panel = matches[0]['id']
    result = dict(format='linnet-n58-lcd-identity-v1' if command == 4 else 'linnet-n58-lcd-status-v1', identity=identity,
                  command=f'{command:02x}',
                  probe_mode='snapshot' if snapshot_only else 'read-id' if command == 4 else 'read-status', readings=readings,
                  independent_ids_match=matching and complete, reference_panel=panel,
                  panel_driver_qualified=False, panel_initialized=False, persistent_writes=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    return result


def gpio_snapshot(directory, output):
    report, _ = _runtime_artifacts(directory)
    if 'read-gpio-state' not in report.get('capabilities', []):
        raise ValueError('This monitor build has no GPIO snapshot operation')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new GPIO diagnostic output')
    device, identity = connect(report['build_id'])
    captures = []
    with device:
        for _ in range(2):
            fields = []
            for value in range(4):
                words = struct.unpack('<16I', device.control(0xc0, 0x71, value=value, length=64))
                if words[-1] != 15:
                    raise RuntimeError('Unexpected GPIO snapshot dimensions')
                fields.append(words[:15])
            captures.append([dict(group=f'{n:X}', pcon=f'{fields[0][n]:08x}',
                                  pdat=f'{fields[1][n]:08x}', punb=f'{fields[2][n]:08x}',
                                  punc=f'{fields[3][n]:08x}') for n in range(15)])
    result = dict(format='linnet-n58-gpio-snapshot-v1', identity=identity,
                  captures=captures, independent_captures_match=captures[0] == captures[1],
                  persistent_writes=False, gpio_writes=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    return result


def board_i2c(directory, output, *, slave, register, count):
    """Read the monitor's native allowlist; register data is never written."""
    if not 1 <= count <= 16 or not (
            slave == 0x73 and 4 <= register and register + count <= 0x40 or
            slave in (0x1c, 0x1d) and count == 1 and
            register in (0x0f, 0x20, 0x21, 0x22, 0x27, 0x29, 0x2b, 0x2d)):
        raise ValueError('Only PMU registers 04..3F and sensor identity/configuration/sample reads are admitted')
    report, _ = _runtime_artifacts(directory)
    if 'read-board-i2c-registers' not in report.get('capabilities', []):
        raise ValueError('This monitor build has no board I2C probe')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new board I2C diagnostic output')
    device, identity = connect(report['build_id'])
    readings = []
    with device:
        for _ in range(2):
            raw = device.control(0xc0, 0x72, value=register, index=(slave << 8) | count,
                                 length=64, timeout_ms=10000)
            if raw[:8] != b'LNN4I2C1' or struct.unpack_from('<I', raw, 12)[0] != count:
                raise RuntimeError('Unexpected board I2C probe response')
            readings.append(dict(status=struct.unpack_from('<I', raw, 8)[0],
                                 data=raw[16:16 + count].hex(),
                                 restored_mask=struct.unpack_from('<I', raw, 52)[0]))
    complete = all(r['status'] == 1 and r['restored_mask'] == 31 for r in readings)
    result = dict(format='linnet-n58-board-i2c-v1', identity=identity,
                  slave=f'{slave:02x}', register=f'{register:02x}', count=count,
                  readings=readings, successful=complete,
                  independent_reads_match=complete and readings[0]['data'] == readings[1]['data'],
                  persistent_writes=False, device_register_data_writes=False)
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    return result


def memory_snapshot(directory, output):
    report, _ = _runtime_artifacts(directory)
    if 'read-memory-controller' not in report.get('capabilities', []):
        raise ValueError('This monitor build has no memory controller snapshot')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new memory controller diagnostic output')
    device, identity = connect(report['build_id'])
    with device:
        captures = [device.control(0xc0, 0x74, length=64) for _ in range(2)]
        clocks = device.control(0xc0, 0x74, value=1, length=64)
        pads = (device.control(0xc0, 0x74, value=2, length=64)
                if 'read-memory-pad-state' in report.get('capabilities', []) else None)
    offsets = (0, 8, 0x100, 0x104, 0x108, 0x10c, 0x110, 0x114,
               0x118, 0x11c, 0x120, 0x124, 0x140, 0x144, 0x148, 0x150)
    result = dict(format='linnet-n58-memory-controller-v1', identity=identity,
                  base='3d700000', registers=[{f'{o:03x}': f'{v:08x}'
                  for o, v in zip(offsets, struct.unpack('<16I', raw))} for raw in captures],
                  independent_reads_match=captures[0] == captures[1],
                  clocks={f'{o:02x}': f'{v:08x}' for o, v in zip(
                      (0, 4, 8, 12, 16, 20, 0x20, 0x24, 0x28, 0x40, 0x44, 0x48, 0x4c, 0x58, 0x68, 0x6c),
                      struct.unpack('<16I', clocks))},
                  initialization_performed=False, memory_accessed=False, persistent_writes=False)
    if pads is not None:
        names = ('gpio_380', 'gpio_384', 'gpio_388', 'chip_id', 'pll_3c',
                 'clock_10', 'clock_14', 'miu_14c')
        values = struct.unpack('<16I', pads)
        result['pad_state'] = {name: f'{value:08x}' for name, value in zip(names, values)}
        result['pad_state_repeated_reads_match'] = values[:8] == values[8:]
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    return result


def _panel_step(device, action):
    raw = device.control(0xc0, 0x76, value=action, index=0x4c4e, length=64, timeout_ms=10000)
    if raw[:8] != b'LNN4DSP1':
        raise RuntimeError('Unexpected staged display response')
    return dict(action=action, status=struct.unpack_from('<I', raw, 8)[0],
                phase=struct.unpack_from('<I', raw, 12)[0], rows=struct.unpack_from('<I', raw, 16)[0],
                active=bool(struct.unpack_from('<I', raw, 20)[0]), power_mode=f'{raw[24]:02x}',
                pixel_format=f'{raw[25]:02x}', previous_power_mode=f'{raw[26]:02x}',
                panel_reset=bool(raw[27]),
                restored_mask=struct.unpack_from('<I', raw, 28)[0], panel_id=raw[32:36].hex())


def _backlight_step(device, action):
    raw = device.control(0xc0, 0x77, value=action, index=0x4c4e, length=64, timeout_ms=10000)
    if raw[:8] != b'LNN4LED1':
        raise RuntimeError('Unexpected temporary backlight response')
    return dict(status=struct.unpack_from('<I', raw, 8)[0],
                active=bool(struct.unpack_from('<I', raw, 12)[0]),
                before=raw[16:18].hex(), current=raw[18:20].hex())


def _panel_close(device):
    state = _panel_step(device, 3)
    if state['status'] != 1 or state['active']:
        return _panel_step(device, 4)
    return dict(state, already_closed=True)


def _hardware_idle(device, report):
    if 'native-saved-backlight-and-hold' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x91, index=0x4c4e, length=64)
        if len(raw) != 64 or raw[:8] != b'LNN4BRD1' or struct.unpack_from('<I', raw, 16)[0]:
            raise RuntimeError('Restore the native backlight before replacing its monitor')
    if 'native-raw-accelerometer' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x90, index=0x4c4e, length=64)
        if len(raw) != 64 or raw[:8] != b'LNN4MOT1' or struct.unpack_from('<I', raw, 56)[0]:
            raise RuntimeError('Restore the native accelerometer before replacing its monitor')
    if 'native-i2c-register-read' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x8f, value=0xffff, length=64)
        if len(raw) != 64 or raw[:8] != b'LNN4IIC1' or struct.unpack_from('<I', raw, 48)[0]:
            raise RuntimeError('Recover the owned native I2C transaction before replacing its monitor')
    if 'native-panel-admission' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x8e, index=0x4c4e, length=64)
        if len(raw) != 64 or raw[:8] != b'LNN4PNL1' or struct.unpack_from('<II', raw, 40) != (0, 0):
            raise RuntimeError('Close the native panel session before replacing its monitor')
    if 'automatic-readonly-fat32' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x88, length=64)
        if raw[:8] != b'LNN4FAT1' or struct.unpack_from('<I', raw, 8)[0] not in (0, 9, 10):
            raise RuntimeError('Finish or abort native filesystem admission before replacing its monitor')
    if 'native-readonly-volume' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x84, length=64)
        if raw[:8] != b'LNN4VOL1' or struct.unpack_from('<I', raw, 8)[0] not in (0, 5, 6):
            raise RuntimeError('Finish or abort native storage reconstruction before replacing its monitor')
    if 'temporary-accelerometer-sampling' in report.get('capabilities', []):
        state = _motion_step(device, 3)
        if state['status'] != 1 or state['active']:
            raise RuntimeError('Restore the temporary accelerometer session before replacing its monitor')
    if 'staged-board-i2c' in report.get('capabilities', []):
        raw = device.control(0xc0, 0x7e, value=7, index=0x4c4e, length=64)
        if raw[:8] != b'LNN4IPR1' or struct.unpack_from('<II', raw, 8) != (1, 0):
            raise RuntimeError('Close the active I2C preparation session before replacing its monitor')
    if 'staged-panel-pattern' in report.get('capabilities', []):
        state = _panel_step(device, 3)
        if state['status'] != 1 or state['active']:
            raise RuntimeError('Close the active display session before replacing its monitor')
    if 'temporary-backlight' in report.get('capabilities', []):
        state = _backlight_step(device, 3 if 'backlight-session-state' in report['capabilities'] else 0)
        if state['status'] != 1 or state['active']:
            raise RuntimeError('Restore the temporary backlight before replacing its monitor')


def _motion_step(device, action):
    raw = device.control(0xc0, 0x7f, value=action, index=0x4c4e, length=64, timeout_ms=10000)
    if raw[:8] != b'LNN4ACC1':
        raise RuntimeError('Unexpected accelerometer session response')
    status, active, address, control = struct.unpack_from('<4I', raw, 8)
    return dict(status=status, active=bool(active), address=f'{address:02x}',
                saved_control=f'{control:02x}', sample_status=f'{raw[24]:02x}',
                xyz=list(struct.unpack_from('<3b', raw, 25)), data_ready=bool(raw[24] & 8))


def sample_motion(directory, output, *, samples=100):
    if type(samples) is not int or not 1 <= samples <= 200:
        raise ValueError('Choose 1..200 bounded accelerometer samples')
    report, _ = _runtime_artifacts(directory)
    if 'temporary-accelerometer-sampling' not in report.get('capabilities', []):
        raise ValueError('This monitor has no temporary accelerometer session')
    destination = _output(output)
    device, identity = connect(report['build_id'])
    result = dict(format='linnet-n58-motion-sampling-v1', phase='selected', identity=identity,
                  persistent_writes=False, rotation_qualified=False, samples=[])
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    try:
        with destination.open('x', encoding='utf-8') as stream:
            stream.write(json.dumps(result, indent=2) + '\n')
    except Exception:
        device.close()
        raise
    started = False
    try:
        _hardware_idle(device, report)
        started = True
        result['admission'] = _motion_step(device, 0)
        save()
        if result['admission']['status'] != 1:
            raise RuntimeError('Accelerometer identity/configuration admission failed')
        time.sleep(.2)
        for _ in range(samples):
            sample = _motion_step(device, 1)
            if sample['status'] != 1 or not sample['active']:
                raise RuntimeError('Accelerometer sample failed')
            result['samples'].append(sample)
            save()
            time.sleep(.02)
        if not any(s['data_ready'] for s in result['samples']):
            raise RuntimeError('Accelerometer never reported new XYZ data')
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        try:
            if started:
                if device.poisoned or device.handle is None:
                    device.close()
                    device, _ = connect(report['build_id'])
                result['restoration'] = _motion_step(device, 2)
                if result['restoration']['status'] != 1 or result['restoration']['active']:
                    raise RuntimeError('Accelerometer configuration restoration failed')
                if report['format'] == 'linnet-n58-sdram-monitor-v1':
                    from tools.link.nano4_memory import verify_runtime_execution
                    result['execution_after_cleanup'] = verify_runtime_execution(device, report)
                if 'error' not in result:
                    result['phase'] = 'restored'
        except Exception as error:
            result.update(phase='cleanup-required', cleanup_error=str(error))
            raise
        finally:
            device.close()
            save()
    return result


def display_pattern(directory, output, *, seconds=30, reset_panel=False):
    if type(seconds) is not int or not 1 <= seconds <= 60:
        raise ValueError('The visible display interval must be 1..60 seconds')
    report, _ = _runtime_artifacts(directory)
    if not {'staged-panel-pattern', 'temporary-backlight'} <= set(report.get('capabilities', [])):
        raise ValueError('This monitor build has no staged display diagnostic')
    if reset_panel and 'panel-soft-reset' not in report.get('capabilities', []):
        raise ValueError('This monitor build has no panel soft reset')
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new display diagnostic output')
    device, identity = connect(report['build_id'])
    result = dict(format='linnet-n58-display-pattern-v1', identity=identity, phase='selected',
                  steps=[], persistent_writes=False, cold_initialization_qualified=False,
                  screen_confirmation=None, panel_reset=reset_panel)
    def save():
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    def step(action):
        state = _panel_step(device, action)
        result['steps'].append(state)
        save()
        if state['status'] != 1:
            raise RuntimeError(f'Display phase {action} failed with status {state["status"]}')
        return state
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    started = False
    try:
        _hardware_idle(device, report)
        started = True
        step(5 if reset_panel else 0)
        if reset_panel:
            time.sleep(.2)
            step(6)
        time.sleep(.2)
        awake = step(3)
        if not int(awake['power_mode'], 16) & 0x10:
            raise RuntimeError('Panel did not leave sleep mode')
        for _ in range(40):
            step(1)
        step(2)
        time.sleep(.02)
        showing = step(3)
        if showing['rows'] != 320 or int(showing['power_mode'], 16) & 0x1c != 0x1c:
            raise RuntimeError('Panel did not report normal display-on state')
        result['backlight_enabled'] = _backlight_step(device, 1)
        save()
        if result['backlight_enabled']['status'] != 1:
            raise RuntimeError('Temporary backlight could not be enabled')
        result['phase'] = 'visible'
        save()
        # Distinguish loss of the running image/USB from a later cleanup I/O
        # failure. Keep an observable handshake throughout camera inspection.
        deadline = time.monotonic() + seconds
        result['visible_handshakes'] = 0
        while time.monotonic() < deadline:
            hello(device, report['build_id'])
            result['visible_handshakes'] += 1
            save()
            time.sleep(min(.5, max(0, deadline - time.monotonic())))
        if 'read-resident-code' in report.get('capabilities', []):
            from tools.link.nano4_memory import runtime_code_readback
            code = runtime_code_readback(device, report)
            result['code_sha256_before_cleanup'] = hashlib.sha256(code).hexdigest()
            save()
            if result['code_sha256_before_cleanup'] != report['sha256']:
                with destination.with_suffix('.runtime.bin').open('xb') as stream:
                    stream.write(code)
                raise RuntimeError('Executing display runtime changed before cleanup')
    except Exception as error:
        result.update(error_type=type(error).__name__, error=str(error))
        raise
    finally:
        errors = []
        if started:
            for name, action in (
                    ('backlight_restored', lambda: _backlight_step(device, 2)),
                    ('display_restored', lambda: _panel_close(device))):
                try:
                    result['cleanup_pending'] = name
                    save()
                    if device.poisoned or device.handle is None:
                        device.close()
                        device, _ = connect(report['build_id'])
                    result[name] = action()
                    if result[name]['status'] != 1 or result[name]['active']:
                        errors.append(name)
                except Exception as error:
                    errors.append(f'{name}: {error}')
        device.close()
        result['cleanup_errors'] = errors
        result.pop('cleanup_pending', None)
        result['phase'] = 'cleanup-required' if errors else 'failed' if 'error' in result else 'restored'
        save()
        if errors:
            raise RuntimeError('Display cleanup incomplete: ' + '; '.join(errors))
    return result


def read_boot_trace(device):
    records = []
    for base in (0, 4):
        raw = b''.join(device.control(0xc0, 0x89, value=base + n, index=0x4c4e, length=64)
                       for n in range(4))
        valid = len(raw) == 256 and raw[:8] == b'LNN4BTR1' and zlib.crc32(raw[:252]) == int.from_bytes(raw[252:], 'little')
        item = dict(valid=valid, source='current' if not base else 'previous',
                    preservation_across_bootrom_reset_qualified=False)
        if valid:
            stage, detail = struct.unpack_from('<2I', raw, 8)
            registers = struct.unpack_from('<5I', raw, 48)
            item.update(stage=stage, detail=detail, build_id=raw[16:48].hex(),
                        usb_snapshot_stage=struct.unpack_from('<I', raw, 68)[0],
                        usb=dict(zip(('grstctl', 'gahbcfg', 'dctl', 'ep0_in_dma', 'ep0_out_dma'),
                                     (f'{n:08x}' for n in registers))),
                        pmu_responses=[raw[124:188].hex(), raw[188:252].hex()])
            failed_stage, failed_detail, snapshot_stage = struct.unpack_from('<3I', raw, 72)
            if failed_stage:
                item['first_failure'] = dict(stage=failed_stage, detail=failed_detail,
                    usb_snapshot_stage=snapshot_stage,
                    usb=[f'{n:08x}' for n in struct.unpack_from('<5I', raw, 84)])
        records.append(item)
    return records


def update(directory, replacement, receipt, *, from_maintenance=False,
           expect_apple=False, apple_wait_seconds=120):
    if type(apple_wait_seconds) is not int or not 1 <= apple_wait_seconds <= 180:
        raise ValueError('Apple USB wait must be between one and 180 seconds')
    if not expect_apple and apple_wait_seconds != 120:
        raise ValueError('An Apple USB wait requires expected Apple selection')
    if from_maintenance:
        from tools.link.nano4_boot_install import _payload
        current, _ = _payload(directory)
    else:
        current, _ = _runtime_artifacts(directory)
    loader, code = _artifacts(replacement)
    report, _ = _boot_artifacts(replacement)
    if expect_apple:
        if loader.get('embedded_apple') is None:
            raise ValueError('Expected Apple selection requires an embedded Apple payload')
        from tools.link.nano4_dfu import _location
        from tools.link.nano4_recovery import _payload, _observe_apple
        apple, _ = _payload(Path(replacement) / 'apple')
        rows = interfaces(pids=(PID,))
        if len(rows) != 1:
            raise RuntimeError('Expected exactly one Nano monitor before Apple selection')
        location = _location(rows[0]['path'])
    destination = _output(receipt)
    result = dict(format='linnet-n58-monitor-update-v1', phase='selected',
                  previous_build=current['build_id'], build_id=report['build_id'],
                  loader_build_id=loader['build_id'],
                  persistent_writes=False, code_execution_verified=False)
    if expect_apple:
        result.update(expected_boot='apple', apple_usb_detected=False,
                      apple_interface_confirmed=False, standalone_boot_verified=False,
                      location=location, apple_payload_build_id=apple['build_id'])
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    try:
        device, _ = connect(current['build_id'])
        with device:
            _hardware_idle(device, current)
            upload_started = time.monotonic()
            upload(device, code)
            result['ram_upload_readback_seconds'] = round(time.monotonic() - upload_started, 3)
            before = hello(device, current['build_id'])
            result['before_handoff_identity'] = before
            if expect_apple:
                result.update(phase='observing-apple-usb',
                              handoff_requested_at=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()))
                destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
            crc = zlib.crc32(code)
            device.control(0x40, 0x57, value=crc & 0xffff, index=crc >> 16)
        if expect_apple:
            return _observe_apple(apple, location, result, wait_seconds=apple_wait_seconds)
        deadline = time.monotonic() + 25
        while time.monotonic() < deadline:
            try:
                device, identity = connect(report['build_id'])
            except (OSError, RuntimeError):
                time.sleep(.2)
                continue
            with device:
                if (report['build_id'] == current['build_id'] and
                        identity['requests'] >= before['requests']):
                    time.sleep(.2)
                    continue
                if report['format'] == 'linnet-n58-sdram-monitor-v1':
                    from tools.link.nano4_memory import verify_runtime_execution
                    result['execution'] = verify_runtime_execution(device, report)
            result.update(phase='monitor-handshake-verified', identity=identity,
                          code_execution_verified=True)
            return result
        raise TimeoutError('Updated monitor did not complete its handshake')
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        if loader.get('embedded_runtime'):
            try:
                device, identity = connect(loader['build_id'])
                with device:
                    raw = device.control(0xc0, 0x7b, length=64)
                    if len(raw) != 64 or raw[:8] != b'LNN4AUT1':
                        raise RuntimeError('Unexpected fallback status')
                    result['sram_fallback'] = dict(identity=identity,
                        status=struct.unpack_from('<I', raw, 8)[0],
                        copy_status=struct.unpack_from('<I', raw, 20)[0],
                        memory_status=struct.unpack_from('<I', raw, 28)[0])
                    if 'boot-stage-trace' in loader.get('capabilities', []):
                        result['sram_fallback']['boot_trace'] = read_boot_trace(device)
            except (OSError, RuntimeError):
                pass
        raise
    finally:
        destination.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')


def read_boot_image(directory, output, bank):
    report, _ = _runtime_artifacts(directory)
    destination = _output(output)
    binary = destination.with_suffix('.boot-image.bin')
    if destination.exists() or binary.exists():
        raise ValueError('Choose a new boot image backup output')
    device, identity = connect(report['build_id'])
    with device:
        def page(number):
            status = struct.unpack('<I', device.control(0xc0, 0x5b, value=number,
                                                       index=bank, length=4, timeout_ms=10000))[0]
            if status != 1:
                raise RuntimeError(f'NAND boot chunk read failed: bank {bank}, page {number}, status {status}')
            return read_staged(device, 0, 1536)
        first = page(0)
        if first[:8] != b'87202.0\x03':
            raise RuntimeError('Unrecognized stored Nano boot image')
        body, data_size, certificate_offset, certificate_size = struct.unpack_from('<4I', first, 12)
        length = 0x600 + certificate_offset + certificate_size
        if not (16 <= body <= certificate_offset <= data_size and
                certificate_offset + certificate_size == data_size and
                0 < certificate_size <= 16384 and 1536 < length <= 256 * 1536):
            raise RuntimeError('Stored Nano boot image has invalid bounds')
        count = (length + 1535) // 1536
        def read():
            return b''.join(page(number) for number in range(count))[:length]
        first, second = read(), read()
        if first != second:
            raise RuntimeError('Independent stored boot image reads differ')
    with binary.open('xb') as stream:
        stream.write(first)
    result = dict(format='linnet-n58-boot-image-read-v1', identity=identity, bank=bank,
                  boot_chunks=count, bytes=length, sha256=hashlib.sha256(first).hexdigest(),
                  independent_reads_match=True, persistent_writes=False,
                  scope='BootROM boot chunks only; not a raw NAND or FTL backup')
    with destination.open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    return result


def read_raw_windows(directory, output, bank, pages):
    if type(bank) is not int or not 0 <= bank < 4 or type(pages) is not int or not 1 <= pages <= 256:
        raise ValueError('Raw boot-area capture is bounded to one bank and at most 256 pages')
    report, _ = _runtime_artifacts(directory)
    destination = _output(output)
    destination.mkdir(exist_ok=False)
    manifest = destination / 'manifest.json'
    result = dict(format='linnet-n58-raw-boot-windows-v1', phase='selected', bank=bank,
                  window_bytes=4352, persistent_writes=False, pages=[],
                  scope='Uncorrected boot-area column windows; not a complete NAND/FTL backup')
    def save():
        manifest.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        device, identity = connect(report['build_id'])
        result['identity'] = identity
        with device:
            def read(number):
                status = struct.unpack('<I', device.control(0xc0, 0x5c, value=number, index=bank,
                                                           length=4, timeout_ms=10000))[0]
                if status != 1:
                    raise RuntimeError(f'Raw NAND read failed: bank {bank}, page {number}, status {status}')
                return read_staged(device, 0, 4352)
            result['phase'] = 'reading'
            for number in range(pages):
                first, second = read(number), read(number)
                if first != second:
                    raise RuntimeError(f'Independent raw reads differ at page {number}')
                with (destination / f'page-{number:03}.bin').open('xb') as stream:
                    stream.write(first)
                result['pages'].append(dict(page=number, sha256=hashlib.sha256(first).hexdigest(),
                                            independent_reads_match=True))
                save()
        result['phase'] = 'captured'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


def read_staged(device, offset, size):
    """Read a bounded staged range using its verified monitor's transfer size."""
    if (type(offset) is not int or type(size) is not int or
            not 0 <= offset <= 0xffff or not 0 <= size <= 0x10000-offset):
        raise ValueError('Monitor staged read exceeds its address window')
    limit = getattr(device, '_nano_raw_readout_bytes', 64)
    if limit not in (64, 4352):
        raise ValueError('Unknown monitor staged-read capability')
    if limit == 4352:
        driver_limit = getattr(device, 'control_read_limit', 4352)
        if driver_limit not in (2048, 4352):
            raise ValueError('Unknown driver staged-read transfer bound')
        limit = min(limit, driver_limit)
    chunks = []
    for start in range(0, size, limit):
        length = min(limit, size-start)
        data = device.control(0xc0, 0x56, value=offset+start, length=length)
        if len(data) != length:
            raise OSError('Monitor staged read returned a short transfer')
        chunks.append(data)
    return b''.join(chunks)


def raw_page(device, bank, row):
    """Read one bounded investigation window, without ECC correction."""
    if type(bank) is not int or not 0 <= bank < 4 or type(row) is not int or not 0 <= row < 0x100000:
        raise ValueError('Raw NAND address is outside the monitor bounds')
    status = struct.unpack('<I', device.control(
        0xc0, 0x5d, value=row & 0xffff, index=bank | ((row >> 16) << 2),
        length=4, timeout_ms=10000))[0]
    if status != 1:
        raise RuntimeError(f'Raw NAND read failed: bank {bank}, row {row}, status {status}')
    return read_staged(device, 0, 4352)


def read_raw_rows(directory, output, bank, start, count, stride):
    """Capture explicit physical rows twice; this does not qualify a writer."""
    if (any(type(n) is not int for n in (bank, start, count, stride)) or
            not 0 <= bank < 4 or not 1 <= count <= 4096 or not 1 <= stride <= 256 or
            start < 0 or start + (count - 1) * stride >= 0x100000):
        raise ValueError('Invalid bounded raw row selection')
    report, _ = _runtime_artifacts(directory)
    destination = _output(output)
    destination.mkdir(exist_ok=False)
    manifest = destination / 'manifest.json'
    result = dict(format='linnet-n58-raw-rows-v1', phase='selected', bank=bank,
                  start=start, count=count, stride=stride, window_bytes=4352,
                  persistent_writes=False, pages=[],
                  scope='Uncorrected physical column windows; not a complete NAND/FTL backup')
    def save():
        manifest.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        device, identity = connect(report['build_id'])
        result['identity'] = identity
        with device:
            for row in range(start, start + count * stride, stride):
                first, second = raw_page(device, bank, row), raw_page(device, bank, row)
                if first != second:
                    raise RuntimeError(f'Independent raw reads differ at row {row}')
                with (destination / f'row-{row:06x}.bin').open('xb') as stream:
                    stream.write(first)
                result['pages'].append(dict(row=row, sha256=hashlib.sha256(first).hexdigest(),
                                            independent_reads_match=True))
                result['phase'] = 'reading'
                save()
        result['phase'] = 'captured'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


def usb_hardware(directory,output):
    """Read controller capabilities twice; never allocate endpoints or DMA."""
    report,_=_runtime_artifacts(directory)
    if 'read-usb-controller-hardware' not in report.get('capabilities',[]):
        raise ValueError('Select the bounded USB-hardware inspection monitor')
    destination=_output(output)
    if destination.exists():raise ValueError('Choose a new USB-hardware receipt')
    device,identity=connect(report['build_id'])
    with device:
        first=device.control(0xc0,0x52,value=1,length=64)
        second=device.control(0xc0,0x52,value=1,length=64)
    if len(first)!=64 or len(second)!=64 or first[:8]!=b'LNN4UHW1' or second[:8]!=first[:8] or first[8:28]!=second[8:28]:
        raise ValueError('USB controller capability observations differ')
    names=('gsnpsid','ghwcfg1','ghwcfg2','ghwcfg3','ghwcfg4','grxfsiz','gnptxfsiz',
           'gnptxsts','gotgctl','gahbcfg','gusbcfg','grstctl','dcfg','dctl')
    result=dict(format='linnet-n58-usb-hardware-observation-v1',identity=identity,
        first=dict(zip(names,(f'{v:08x}' for v in struct.unpack_from('<14I',first,8)))),
        second=dict(zip(names,(f'{v:08x}' for v in struct.unpack_from('<14I',second,8)))),
        static_hardware_fields_match=True,persistent_writes=False,endpoint_allocation=False)
    destination.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    return result


def diagnose(directory, output, *, dump_rom=False):
    report, _ = _runtime_artifacts(directory)
    destination = _output(output)
    if destination.exists():
        raise ValueError('Choose a new monitor diagnostic output')
    device, identity = connect(report['build_id'])
    with device:
        registers = struct.unpack('<16I', device.control(0xc0, 0x52, length=64))
        result = dict(format='linnet-n58-monitor-diagnostic-v1', identity=identity,
                      persistent_writes=False, registers=[f'{n:08x}' for n in registers])
        if 'execution-location' in report.get('capabilities', []):
            result['execution'] = execution_location(device)
        if 'boot-stage-trace' in report.get('capabilities', []):
            result['boot_trace'] = read_boot_trace(device)
        if dump_rom:
            def read():
                return b''.join(device.control(0xc0, 0x51, value=offset, length=64)
                                for offset in range(0, 65536, 64))
            first, second = read(), read()
            if first != second:
                raise RuntimeError('Independent BootROM reads differ')
            rom = destination.with_suffix('.bootrom.bin')
            with rom.open('xb') as stream:
                stream.write(first)
            result['bootrom'] = dict(bytes=len(first), sha256=hashlib.sha256(first).hexdigest(),
                                     independent_reads_match=True)
        with destination.open('x', encoding='utf-8') as stream:
            stream.write(json.dumps(result, indent=2) + '\n')
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action', required=True)
    diagnostic = commands.add_parser('diagnose')
    diagnostic.add_argument('--output', type=Path, required=True)
    diagnostic.add_argument('--dump-rom', action='store_true')
    nand = commands.add_parser('nand-identify')
    nand.add_argument('--output', type=Path, required=True)
    lcd = commands.add_parser('lcd-identify')
    lcd.add_argument('--output', type=Path, required=True)
    lcd.add_argument('--snapshot-only', action='store_true')
    lcd_status = commands.add_parser('lcd-status')
    lcd_status.add_argument('--output', type=Path, required=True)
    lcd_status.add_argument('--command', type=lambda n: int(n, 0), choices=range(0x0a, 0x10), required=True)
    gpio = commands.add_parser('gpio-snapshot')
    gpio.add_argument('--output', type=Path, required=True)
    i2c = commands.add_parser('board-i2c')
    i2c.add_argument('--output', type=Path, required=True)
    i2c.add_argument('--slave', type=lambda n: int(n, 0), required=True)
    i2c.add_argument('--register', type=lambda n: int(n, 0), required=True)
    i2c.add_argument('--count', type=int, default=1)
    memory = commands.add_parser('memory-snapshot')
    memory.add_argument('--output', type=Path, required=True)
    display = commands.add_parser('display-pattern')
    display.add_argument('--output', type=Path, required=True)
    display.add_argument('--seconds', type=int, default=30)
    display.add_argument('--reset-panel', action='store_true')
    motion = commands.add_parser('motion-sample')
    motion.add_argument('--output', type=Path, required=True)
    motion.add_argument('--samples', type=int, default=100)
    upgrade = commands.add_parser('update')
    upgrade.add_argument('--replacement', type=Path, required=True)
    upgrade.add_argument('--receipt', type=Path, required=True)
    upgrade.add_argument('--from-maintenance', action='store_true',
                         help='Return from an explicitly identified primary maintenance payload to read-only code')
    upgrade.add_argument('--expect-apple', action='store_true',
                         help='Observe Apple USB on the same port after a Hold-selection RAM loader')
    upgrade.add_argument('--apple-wait-seconds', type=int, default=120,
                         help='Bound Apple USB observation to 1..180 seconds (default: 120)')
    boot_read = commands.add_parser('read-boot-image')
    boot_read.add_argument('--output', type=Path, required=True)
    boot_read.add_argument('--bank', type=int, choices=range(4), default=0)
    raw_read = commands.add_parser('read-raw-windows')
    raw_read.add_argument('--output', type=Path, required=True)
    raw_read.add_argument('--bank', type=int, choices=range(4), default=0)
    raw_read.add_argument('--pages', type=int, choices=range(1, 257), required=True)
    rows = commands.add_parser('read-raw-rows')
    rows.add_argument('--output', type=Path, required=True)
    rows.add_argument('--bank', type=int, choices=range(4), required=True)
    rows.add_argument('--start', type=int, required=True)
    rows.add_argument('--count', type=int, required=True)
    rows.add_argument('--stride', type=int, default=1)
    for command in (diagnostic, nand, lcd, lcd_status, gpio, i2c, memory, display, motion, upgrade, boot_read, raw_read, rows):
        command.add_argument('--directory', type=Path, default=ROOT / 'out/dev/nano4g-n58s/bootstrap')
    args = parser.parse_args()
    if args.action == 'diagnose':
        result = diagnose(args.directory, args.output, dump_rom=args.dump_rom)
    elif args.action == 'nand-identify':
        result = identify_nand(args.directory, args.output)
    elif args.action == 'lcd-identify':
        result = identify_lcd(args.directory, args.output, snapshot_only=args.snapshot_only)
    elif args.action == 'lcd-status':
        result = identify_lcd(args.directory, args.output, command=args.command)
    elif args.action == 'gpio-snapshot':
        result = gpio_snapshot(args.directory, args.output)
    elif args.action == 'board-i2c':
        result = board_i2c(args.directory, args.output, slave=args.slave,
                          register=args.register, count=args.count)
    elif args.action == 'memory-snapshot':
        result = memory_snapshot(args.directory, args.output)
    elif args.action == 'display-pattern':
        result = display_pattern(args.directory, args.output, seconds=args.seconds, reset_panel=args.reset_panel)
    elif args.action == 'motion-sample':
        result = sample_motion(args.directory, args.output, samples=args.samples)
    elif args.action == 'update':
        result = update(args.directory, args.replacement, args.receipt,
                        from_maintenance=args.from_maintenance, expect_apple=args.expect_apple,
                        apple_wait_seconds=args.apple_wait_seconds)
    elif args.action == 'read-boot-image':
        result = read_boot_image(args.directory, args.output, args.bank)
    elif args.action == 'read-raw-rows':
        result = read_raw_rows(args.directory, args.output, args.bank,
                               args.start, args.count, args.stride)
    else:
        result = read_raw_windows(args.directory, args.output, args.bank, args.pages)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
