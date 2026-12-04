"""Build isolated Nano 4G SRAM diagnostics and explicit maintenance payloads."""
import argparse
import hashlib
import json
import struct
from pathlib import Path
import tomllib
import zlib

from tools.studio.build import run, toolchain
from tools.studio.targets import ROOT


def build(output=None, *, apple_handoff=False, boot_backup=False, boot_install=False,
          first_stage_directory=None, sdram=False, embedded_runtime_directory=None,
          apple_autoboot=False, embedded_apple_directory=None, volume_autoboot=False,
          filesystem_autoboot=False, compact_runtime=False, boot_trace=True,
          native_image_reader=False, native_platform_info=False, native_timer=False,
          native_panel=False, native_display=False, native_i2c=False, native_motion=False,
          native_board=False, native_boot_screens=False, native_irq_info=False,
          development_image_directory=None, compress_runtime=False, compact_bch_tables=False,
          installation_template=False, guarded_recovery=False, recovery_package_directory=None,
          boot_source_preflight=False,boot_prefix_prepare=False,boot_prefix_restore=False,closed_root_record=None,
          guarded_previous_directory=None,boot_initial_cleanup=False,closed_root_initial_os=None,boot_restored_cleanup=False,
          exact_ecc_tables=False, raw_readout_candidate=False, guarded_startup_display=False):
    if type(guarded_startup_display) is not bool or (guarded_startup_display and not guarded_recovery):
        raise ValueError('Early startup display requires the isolated guarded recovery runtime')
    if type(raw_readout_candidate) is not bool or (raw_readout_candidate and
            (sdram or apple_handoff or embedded_runtime_directory is not None or
             embedded_apple_directory is not None or guarded_recovery or volume_autoboot or filesystem_autoboot)):
        raise ValueError('Full-page readout requires an isolated SRAM monitor or maintenance role')
    if type(boot_restored_cleanup) is not bool or (boot_restored_cleanup and (
            boot_initial_cleanup or closed_root_record is not None or boot_prefix_restore or
            boot_prefix_prepare or boot_install or boot_backup)):
        raise ValueError('Restored Apple cleanup requires its isolated secondary-only role')
    if boot_restored_cleanup:boot_source_preflight=True
    if closed_root_initial_os is not None and (guarded_previous_directory is None or boot_initial_cleanup):
        raise ValueError('Initial native OS proposal requires exact guarded primary replacement')
    if type(boot_initial_cleanup) is not bool or (boot_initial_cleanup and (
            closed_root_record is None or boot_prefix_restore or boot_prefix_prepare or boot_install or boot_backup)):
        raise ValueError('Initial namespace cleanup requires an isolated exact CLOSED Root preflight')
    if boot_initial_cleanup:boot_source_preflight=True
    if closed_root_record is not None and not (boot_prefix_restore or boot_initial_cleanup):
        raise ValueError('Exact initial CLOSED Root restoration requires isolated prefix restoration')
    closed_root_binding=None
    guarded_descriptor=None
    if guarded_previous_directory is not None and (closed_root_record is None or not boot_prefix_restore):
        raise ValueError('Guarded primary replacement requires an exact initial CLOSED Root and Apple restoration')
    if type(boot_prefix_restore) is not bool or (boot_prefix_restore and (not boot_install or boot_prefix_prepare or boot_source_preflight)):
        raise ValueError('Prepared-prefix Apple restoration requires isolated primary maintenance')
    if type(boot_prefix_prepare) is not bool or (boot_prefix_prepare and boot_source_preflight):
        raise ValueError('Select either read-only source preflight or separate prefix maintenance')
    if boot_prefix_prepare:
        boot_source_preflight=True
    if type(boot_source_preflight) is not bool or (boot_source_preflight and (
            boot_backup or boot_install or apple_handoff or sdram or embedded_runtime_directory is not None)):
        raise ValueError('Source-aware recovery preflight is an isolated read-only SRAM mode')
    if boot_source_preflight:
        boot_backup=True
    if type(exact_ecc_tables) is not bool or (exact_ecc_tables and (
            not boot_backup or boot_install or sdram or apple_handoff or
            embedded_runtime_directory is not None or volume_autoboot or filesystem_autoboot)):
        raise ValueError('Exact ECC tables require an isolated SRAM backup or secondary maintenance role')
    if type(guarded_recovery) is not bool or (guarded_recovery and not (
            sdram and compact_runtime and compact_bch_tables and filesystem_autoboot and native_image_reader and
            not boot_trace and development_image_directory is None and not native_platform_info and
            not native_timer and not native_panel and not native_i2c)):
        raise ValueError('Guarded recovery requires the isolated compact read-only FAT/image runtime without USB diagnostics')
    if recovery_package_directory is not None and (installation_template or
            embedded_runtime_directory is None or embedded_apple_directory is None):
        raise ValueError('INS2 preparation requires an embedded guarded runtime and Apple recovery; INS1 is separate')
    if type(installation_template) is not bool or (installation_template and
            (embedded_runtime_directory is None or embedded_apple_directory is None)):
        raise ValueError('Installation template requires both prebuilt runtime and Apple recovery')
    if type(compact_bch_tables) is not bool or (compact_bch_tables and not (sdram and compact_runtime)):
        raise ValueError('Compact BCH tables require an explicit compact SDRAM runtime')
    if type(compress_runtime) is not bool or (compress_runtime and embedded_runtime_directory is None):
        raise ValueError('Runtime compression requires an explicit embedded-runtime first stage')
    if development_image_directory is not None and not (sdram and native_image_reader and compact_runtime):
        raise ValueError('Development OS boot requires the compact SDRAM native image reader')
    if native_irq_info and not (native_timer and native_platform_info):
        raise ValueError('Native IRQ identity requires the observable native-timer runtime')
    if native_boot_screens and not native_display:
        raise ValueError('Native boot screens require native presentation')
    if native_board and not native_i2c:
        raise ValueError('Native board controls require the native I2C driver')
    if native_motion and not native_i2c:
        raise ValueError('Native motion requires the native board I2C driver')
    if native_i2c and not (native_timer and compact_runtime):
        raise ValueError('Native board I2C requires the compact native-timer runtime')
    if native_display and not native_panel:
        raise ValueError('Native presentation requires the native panel driver')
    if native_panel and not (native_timer and compact_runtime):
        raise ValueError('Native panel exercise requires the compact native-timer runtime')
    if native_timer and not (sdram and native_platform_info):
        raise ValueError('Native timer admission requires an observable SDRAM platform runtime')
    if native_image_reader and not (sdram and filesystem_autoboot):
        raise ValueError('Native image preparation requires the SDRAM FAT32 runtime')
    if filesystem_autoboot:
        volume_autoboot = True
    if boot_install:
        boot_backup = True
    if apple_handoff and boot_backup:
        raise ValueError('Apple handoff and NAND backup are separate payloads')
    if sdram and (apple_handoff or boot_backup):
        raise ValueError('SDRAM runtime and boot maintenance are separate payloads')
    if volume_autoboot and not sdram:
        raise ValueError('Automatic storage reconstruction requires the SDRAM runtime')
    if compact_runtime and not (sdram and (filesystem_autoboot or native_panel or native_i2c)):
        raise ValueError('The compact runtime requires native FAT32 or an isolated native board driver')
    if embedded_runtime_directory is not None and (sdram or apple_handoff or boot_backup):
        raise ValueError('Only the read-only SRAM first stage can embed a runtime')
    if apple_autoboot and not apple_handoff:
        raise ValueError('Automatic Apple entry requires the separate Apple handoff payload')
    if embedded_apple_directory is not None and embedded_runtime_directory is None:
        raise ValueError('Apple selection requires an embedded-runtime SRAM first stage')
    directory = Path(output) if output is not None else ROOT / 'out/dev/nano4g-n58s' / (
        'apple-handoff' if apple_handoff else 'boot-install' if boot_install else
        'boot-backup' if boot_backup else 'sdram-monitor' if sdram else 'bootstrap')
    directory.mkdir(parents=True, exist_ok=True)
    source = ROOT / 'targets/nano4g-n58s/bootstrap'
    development_header = None
    if development_image_directory is not None:
        from tools.studio.nano4_development import load
        development_image, development_bytes = load(development_image_directory)
        development_header = '#define LINNET_N58_DEVELOPMENT_HEADER {' + ','.join(str(n) for n in development_bytes[:128]) + '}\n'
        (directory / 'development_image.h').write_text(development_header, encoding='ascii')
    inputs = [source / name for name in ('start.S', 'handoff.S', 'monitor.c', 'boot_trace.c', 'nand_probe.c', 'lcd_probe.c', 'lcd_display.c', 'i2c_probe.c', 'memory_probe.c', 'memory.ld')]
    if compress_runtime:
        inputs.insert(-1, source / 'packed_runtime.c')
    if native_platform_info:
        inputs.insert(-1, source / 'native_platform_probe.c')
    if native_timer:
        inputs.insert(-1, ROOT / 'hal/arm1176/state.c')
        inputs.insert(-1, ROOT / 'hal/s5l8720/timer.c')
    if native_panel:
        inputs.insert(-1, ROOT / 'hal/s5l8720/lcd_bus.c')
        inputs.insert(-1, ROOT / 'targets/nano4g-n58s/lcd.c')
        inputs.insert(-1, source / 'native_panel_probe.c')
    if native_i2c:
        inputs.insert(-1, ROOT / 'hal/s5l8720/i2c.c')
        inputs.insert(-1, source / 'native_board_probe.c')
    if native_motion:
        inputs.insert(-1, ROOT / 'targets/nano4g-n58s/motion.c')
    if native_board:
        inputs.insert(-1, ROOT / 'targets/nano4g-n58s/board.c')
    if native_boot_screens:
        inputs.insert(-1, ROOT / 'targets/nano4g-n58s/boot_display.c')
    if native_irq_info:
        inputs.insert(-1, ROOT / 'hal/s5l8720/irq.c')
    if native_display:
        spec = tomllib.loads((ROOT / 'targets/nano4g-n58s/target.toml').read_text(encoding='utf-8'))
        if spec['soc'] != 's5l8720' or (spec['lcd_width'], spec['lcd_height']) != (240, 320):
            raise ValueError('Native presentation requires the admitted N58 portrait canvas')
        display_header = ('#ifndef LINNET_TARGET_H\n#define LINNET_TARGET_H\n'
                          '#include "targets/nano4g-n58s/hardware.h"\n'
                          f'#define LINNET_UI_WIDTH {spec["lcd_width"]}u\n'
                          f'#define LINNET_UI_HEIGHT {spec["lcd_height"]}u\n'
                          '#define LINNET_DISPLAY_PIPELINE 0\n#endif\n')
        (directory / 'linnet_target.h').write_text(display_header, encoding='ascii')
        inputs.insert(-1, ROOT / 'hal/s5l8720/display.c')
        if not native_image_reader:
            inputs.insert(-1, ROOT / 'boot/src/linnet_boot.c')
    if not boot_trace:
        inputs.remove(source / 'boot_trace.c')
    if sdram:
        inputs[-1] = source / 'sdram.ld'
        inputs.insert(-1, source / 'nand_metadata.c')
        inputs.insert(-1, source / 'nand_volume.c')
        inputs.insert(-1, source / 'bch.c')
        inputs.insert(-1, source / 'media_page.c')
        inputs.insert(-1, ROOT / 'kernel/memory.S')
        if filesystem_autoboot:
            inputs.insert(-1, source / 'nand_filesystem.c')
            inputs.insert(-1, ROOT / 'services/storage/fat32.c')
            identity_header = ROOT / 'services/storage/fat32.h'
        if native_image_reader and not development_header:
            inputs.insert(-1, ROOT / 'boot/src/linnet_boot.c')
        if development_header:
            inputs.insert(-1, source / 'development_boot.c')
            inputs.insert(-1, source / 'development_enter.S')
            inputs.insert(-1, ROOT / 'boot/src/sha256.c')
            if not native_timer:inputs.insert(-1, ROOT / 'hal/arm1176/state.c')
        if compact_runtime:
            omitted_inputs = {'lcd_display.c', 'nand_metadata.c'}
            if not native_panel:
                omitted_inputs.add('lcd_probe.c')
            inputs = [p for p in inputs if p.name not in omitted_inputs]
    if guarded_startup_display:
        for path in (source/'startup_splash.c',ROOT/'hal/s5l8720/timer.c',
                     ROOT/'hal/s5l8720/lcd_bus.c',
                     ROOT/'hal/s5l8720/i2c.c',ROOT/'targets/nano4g-n58s/board.c'):
            inputs.insert(-1,path)
    if guarded_recovery:
        inputs = [p for p in inputs if p.name not in ('monitor.c','handoff.S','i2c_probe.c')]
        for name in ('guarded_recovery','journal_root','recovery_root','recovery_root_scan',
                     'recovery_region','recovery_map','recovery_scan','recovery_installation',
                     'recovery_load','boot_page','volume_raw_source','native_boot_handoff'):
            inputs.insert(-1,source/(name+'.c'))
        for path in (source/'development_enter.S',ROOT/'boot/src/sha256.c',
                     ROOT/'hal/arm1176/state.c',ROOT/'services/audio/vorbis/division.c'):
            inputs.insert(-1,path)
    if boot_restored_cleanup:
        for name in ('restored_cleanup','recovery_root','journal_root','recovery_map'):
            inputs.insert(-1,source/(name+'.c'))
        inputs.insert(-1,ROOT/'boot/src/linnet_boot.c')
        from tools.link.nano4_restored_cleanup import UNBOUND
        header='#define LINNET_RESTORED_CLEANUP_PARAMETERS {'+','.join(str(n) for n in UNBOUND)+'}\n'
        (directory/'restored_cleanup_parameters.h').write_text(header,encoding='ascii')
    runtime = None
    runtime_storage = None
    binding_stage = None
    if embedded_runtime_directory is not None:
        from tools.link.nano4_monitor import _artifacts
        runtime, runtime_code = _artifacts(embedded_runtime_directory, sdram=True)
        guarded_source=runtime.get('guarded_recovery_runtime') is True
        if (runtime.get('sdram_profile') != 'n58-32mib-apple-104' or
                (not guarded_source and not {'execution-location', 'read-resident-code', 'read-memory-pad-state'} <=
                 set(runtime.get('capabilities', [])))):
            raise ValueError('The embedded runtime lacks native execution/admission diagnostics')
        if guarded_source and (recovery_package_directory is None or boot_trace or not compress_runtime):
            raise ValueError('Guarded source requires an INS2 recovery package, bounded compression and trace-disabled SRAM shell')
        if recovery_package_directory is not None and not guarded_source:
            raise ValueError('INS2 may only bind a Root4-before-FAT guarded runtime')
        runtime_code += bytes((-len(runtime_code)) % 4)
        child = directory / 'runtime'
        if child.is_symlink():
            raise ValueError('Embedded runtime output must be a real directory')
        child.mkdir(exist_ok=True)
        runtime_manifest = json.dumps(runtime, indent=2) + '\n'
        (child / 'monitor.json').write_bytes(runtime_manifest.encode('utf-8'))
        (child / 'monitor.bin').write_bytes(runtime_code[:runtime['bytes']])
        runtime_storage = runtime_code
        if compress_runtime:
            from tools.link.nano4_packed import pack
            if runtime.get('guarded_startup_display') is True:
                from tools.link.nano4_packed import pack_compact
                runtime_storage=pack_compact(runtime_code)
            else:
                runtime_storage=pack(runtime_code)
            if len(runtime_storage) >= len(runtime_code):
                raise ValueError('Packed runtime does not reduce the embedded image')
        (directory / 'embedded_runtime.bin').write_bytes(runtime_storage)
        runtime_header = ('#define LINNET_N58_EMBEDDED_BYTES ' + str(len(runtime_code)) + 'u\n' +
                          '#define LINNET_N58_EMBEDDED_CRC 0x' + f'{zlib.crc32(runtime_code):08x}' + 'u\n' +
                          '#define LINNET_N58_EMBEDDED_BUILD {' +
                          ','.join(str(n) for n in bytes.fromhex(runtime['build_id'])) + '}\n')
        if compress_runtime:
            runtime_header += (f'#define LINNET_N58_STORED_BYTES {len(runtime_storage)}u\n'
                               f'#define LINNET_N58_STORED_CRC 0x{zlib.crc32(runtime_storage):08x}u\n')
        (directory / 'embedded_runtime.h').write_text(runtime_header, encoding='ascii')
        inputs.insert(-1, source / 'embedded_runtime.S')
        # The first stage transfers to its complete SDRAM diagnostics before
        # USB startup. Keep its SRAM recovery shell small enough to carry the
        # larger native storage runtime; display/sensor diagnostics live there.
        inputs = [p for p in inputs if p.name not in ('lcd_probe.c', 'lcd_display.c')]
    apple_runtime = None
    apple_storage = None
    if embedded_apple_directory is not None:
        from tools.link.nano4_recovery import _payload
        apple_runtime, apple_code = _payload(embedded_apple_directory)
        if apple_runtime.get('automatic_apple_entry') is not True:
            raise ValueError('The embedded Apple payload must enter the verified image automatically')
        apple_code += bytes((-len(apple_code)) % 4)
        child = directory / 'apple'
        if child.is_symlink():
            raise ValueError('Embedded Apple output must be a real directory')
        child.mkdir(exist_ok=True)
        apple_manifest = json.dumps(apple_runtime, indent=2) + '\n'
        (child / 'monitor.json').write_bytes(apple_manifest.encode('utf-8'))
        (child / 'monitor.bin').write_bytes(apple_code[:apple_runtime['bytes']])
        apple_storage=apple_code
        if runtime.get('guarded_recovery_runtime') is True:
            from tools.link.nano4_packed import pack
            if runtime.get('guarded_startup_display') is True:
                from tools.link.nano4_packed import pack_compact
                apple_storage=pack_compact(apple_code)
            else:
                apple_storage=pack(apple_code)
        (directory / 'embedded_apple.bin').write_bytes(apple_storage)
        apple_header = ('#define LINNET_N58_APPLE_BYTES ' + str(len(apple_code)) + 'u\n' +
                        '#define LINNET_N58_APPLE_CRC 0x' + f'{zlib.crc32(apple_code):08x}' + 'u\n')
        if apple_storage!=apple_code:
            apple_header+=(f'#define LINNET_N58_APPLE_STORED_BYTES {len(apple_storage)}u\n'
                           f'#define LINNET_N58_APPLE_STORED_CRC 0x{zlib.crc32(apple_storage):08x}u\n')
        (directory / 'embedded_apple.h').write_text(apple_header, encoding='ascii')
    descriptor = None
    if installation_template:
        from tools.link.nano4_installation import template
        descriptor = template(bytes.fromhex(runtime['build_id']),bytes.fromhex(runtime['sha256']),
                              bytes.fromhex(apple_runtime['apple_image_sha256']),development=True)
        (directory / 'installation.bin').write_bytes(descriptor)
    if recovery_package_directory is not None:
        from tools.studio.nano4_recovery_package import load as load_recovery
        from tools.link.nano4_recovery_installation import template as recovery_template
        recovery_report,recovery_image=load_recovery(recovery_package_directory)
        descriptor=recovery_template(bytes.fromhex(recovery_report['build_id']),
            bytes.fromhex(recovery_report['sha256']),bytes.fromhex(apple_runtime['apple_image_sha256']),
            len(recovery_image),development=True)
        (directory/'installation.bin').write_bytes(descriptor)
        child=directory/'recovery';child.mkdir(exist_ok=True)
        (child/'image.json').write_text(json.dumps(recovery_report,indent=2)+'\n',encoding='utf-8')
        (child/'RECOVERY.LOS').write_bytes(recovery_image)
    if apple_handoff:
        inputs = [p for p in inputs if p.name not in (
            'lcd_probe.c', 'lcd_display.c', 'i2c_probe.c', 'memory_probe.c')]
        inputs[-1] = source / 'apple_handoff.ld'
        inputs.insert(-1, source / 'apple_handoff.c')
        inputs.insert(-1, ROOT / 'boot/src/sha256.c')
    if boot_backup:
        ecc_source = 'bch_exact_sram.c' if exact_ecc_tables else 'bch.c'
        for path in (source / 'boot_backup.c', source / ecc_source, ROOT / 'boot/src/sha256.c',
                     ROOT / 'kernel/memory.S'):
            inputs.insert(-1, path)
    if boot_source_preflight or boot_prefix_restore:
        inputs.insert(-1,ROOT/'services/audio/vorbis/division.c')
    if boot_prefix_prepare:
        for path in ('services/state/store.c','boot/src/linnet_boot.c'):
            inputs.insert(-1,ROOT/path)
    chain = toolchain()
    identity = hashlib.sha256(b'linnet-n58-readonly-monitor-v1\0')
    if exact_ecc_tables:
        identity.update(b'LINNET_N58_EXACT_ECC_NIBBLE_TABLES\0')
    if boot_source_preflight:
        identity.update(b'LINNET_N58_BOOT_SOURCE_PREFLIGHT\0')
    if boot_prefix_prepare:
        identity.update(b'LINNET_N58_BOOT_PREFIX_PREPARE\0')
        for path in ('services/state/store.h','boot/include/linnet_boot.h','boot/src/crc32.inc','boot/src/crc32_slice4.inc'):
            identity.update((ROOT/path).read_bytes())
    if boot_prefix_restore:
        identity.update(b'LINNET_N58_BOOT_PREFIX_RESTORE\0')
    if boot_restored_cleanup:
        identity.update(b"LINNET_N58_RESTORED_APPLE_CLEANUP\0")
        identity.update((directory/'restored_cleanup_parameters.h').read_bytes())
        for name in ('restored_cleanup.h','recovery_root.h','journal_root.h','recovery_map.h',
                     'recovery_context.h','recovery_plan_lz4.h'):
            identity.update((source/name).read_bytes())
    if boot_initial_cleanup:
        identity.update(b'LINNET_N58_INITIAL_CLOSED_CLEANUP\0')
    identity.update((source / 'boot_trace.h').read_bytes())
    if raw_readout_candidate:identity.update(b'LINNET_N58_RAW_READOUT_V2\0')
    if boot_trace:
        identity.update(b'LINNET_N58_BOOT_TRACE\0')
    if native_platform_info:
        identity.update(b'LINNET_N58_NATIVE_PLATFORM_INFO\0')
        identity.update((ROOT / 'boot/include/linnet_bytes.h').read_bytes())
    if native_timer:
        identity.update(b'LINNET_N58_NATIVE_TIMER\0')
        identity.update((ROOT / 'hal/arm1176/state.h').read_bytes())
        identity.update((ROOT / 'hal/s5l8720/timer.h').read_bytes())
    if native_panel:
        identity.update(b'LINNET_N58_NATIVE_PANEL\0')
        identity.update((ROOT / 'hal/s5l8720/lcd_bus.h').read_bytes())
        identity.update((ROOT / 'targets/nano4g-n58s/lcd.h').read_bytes())
    if native_i2c:
        identity.update(b'LINNET_N58_NATIVE_I2C\0')
        identity.update((ROOT / 'hal/s5l8720/i2c.h').read_bytes())
        identity.update((ROOT / 'boot/include/linnet_bytes.h').read_bytes())
    if native_motion:
        identity.update(b'LINNET_N58_NATIVE_MOTION\0')
        identity.update((ROOT / 'targets/nano4g-n58s/motion.h').read_bytes())
    if native_board:
        identity.update(b'LINNET_N58_NATIVE_BOARD\0')
        identity.update((ROOT / 'targets/nano4g-n58s/board.h').read_bytes())
    if native_boot_screens:
        identity.update(b'LINNET_N58_NATIVE_BOOT_SCREENS\0')
        identity.update((ROOT / 'ui/profiles/color320/boot_font.h').read_bytes())
        identity.update((ROOT / 'hal/api/platform.h').read_bytes())
    if native_irq_info:
        identity.update(b'LINNET_N58_NATIVE_IRQ_INFO\0')
        identity.update((ROOT / 'hal/s5l8720/irq.h').read_bytes())
        identity.update((ROOT / 'hal/s5l8720/memory_layout.h').read_bytes())
    if native_display:
        identity.update(b'LINNET_N58_NATIVE_DISPLAY\0')
        identity.update(display_header.encode('ascii'))
        for path in ('targets/nano4g-n58s/hardware.h', 'hal/s5l8720/memory_layout.h',
                     'hal/api/display.h', 'boot/include/linnet_boot.h',
                     'boot/src/crc32.inc', 'boot/src/crc32_slice4.inc'):
            identity.update((ROOT / path).read_bytes())
    if sdram:
        identity.update(b'LINNET_N58_SDRAM_RUNTIME\0')
        identity.update(b'LINNET_N58_BCH_FAST\0')
        identity.update((source / 'bch.h').read_bytes())
        identity.update((source / 'media_page.h').read_bytes())
        identity.update((source / 'volume_source.h').read_bytes())
        identity.update((source / 'volume_evidence.h').read_bytes())
        identity.update((source / 'volume_checkpoint.h').read_bytes())
        identity.update((source / 'volume_raw_source.h').read_bytes())
        identity.update((source / 'volume_initial.h').read_bytes())
        identity.update((source / 'volume_boot.h').read_bytes())
    if apple_autoboot:
        identity.update(b'LINNET_N58_APPLE_AUTOBOOT\0')
    if volume_autoboot:
        identity.update(b'LINNET_N58_VOLUME_AUTOBOOT\0')
    if filesystem_autoboot:
        identity.update(b'LINNET_N58_FILESYSTEM_AUTOBOOT\0')
        identity.update(identity_header.read_bytes())
        identity.update((ROOT / 'boot/include/linnet_bytes.h').read_bytes())
    if native_image_reader:
        identity.update(b'LINNET_N58_NATIVE_IMAGE_READER\0')
        identity.update((ROOT / 'boot/include/linnet_boot.h').read_bytes())
        identity.update((ROOT / 'boot/src/crc32.inc').read_bytes())
        identity.update((ROOT / 'boot/src/crc32_slice4.inc').read_bytes())
    if development_header:
        identity.update(b'LINNET_N58_DEVELOPMENT_BOOT\0')
        identity.update(b'LINNET_N58_MINIMAL_RECOVERY\0LINNET_N58_AUTONOMOUS_RUNTIME\0')
        identity.update(development_header.encode('ascii'))
        for path in ('hal/s5l8720/memory_layout.h','hal/arm1176/state.h',
                     'boot/include/sha256.h','boot/src/sha256_compress.inc'):
            identity.update((ROOT / path).read_bytes())
    if compact_runtime:
        identity.update(b'LINNET_N58_COMPACT_RUNTIME\0')
    if compact_bch_tables:
        identity.update(b'LINNET_N58_COMPACT_BCH_TABLES\0')
    if runtime is not None:
        identity.update(b'LINNET_N58_EMBEDDED_SDRAM\0')
        if compress_runtime:
            identity.update(b'LINNET_N58_COMPRESSED_RUNTIME_LZ1\0')
            identity.update((source / 'packed_runtime.h').read_bytes())
            identity.update((ROOT / 'tools/link/nano4_packed.py').read_bytes())
            identity.update(runtime_storage)
        if 'native-readonly-development-boot' in runtime.get('capabilities', []):
            identity.update(b'LINNET_N58_MINIMAL_RECOVERY\0')
        identity.update(b'LINNET_N58_COMPACT_LOADER\0')
        identity.update(runtime_header.encode('ascii'))
        identity.update(runtime_manifest.encode('utf-8'))
        identity.update(runtime_code)
    if apple_runtime is not None:
        identity.update(b'LINNET_N58_EMBEDDED_APPLE\0')
        identity.update(apple_header.encode('ascii'))
        identity.update(apple_manifest.encode('utf-8'))
        identity.update(apple_code)
        identity.update(apple_storage)
    if descriptor is not None:
        identity.update(b'LINNET_N58_INSTALLATION_TEMPLATE\0')
        identity.update(descriptor)
        identity.update((ROOT / ('tools/link/nano4_recovery_installation.py' if recovery_package_directory is not None
                                else 'tools/link/nano4_installation.py')).read_bytes())
    if guarded_recovery:
        identity.update(b'LINNET_N58_GUARDED_RECOVERY_RUNTIME\0LINNET_N58_BOOT_RAW_SOURCE_CANDIDATE\0THIN_LTO_THUMB_LIBRARIES_V2_NATIVE_VIEW\0')
        for path in sorted(source.glob('*.h')):
            identity.update(path.name.encode()+b'\0'+path.read_bytes())
        for path in ('hal/arm1176/state.h','hal/s5l8720/memory_layout.h','boot/include/sha256.h',
                     'boot/src/sha256_compress.inc'):
            identity.update((ROOT/path).read_bytes())
    if runtime is not None and runtime.get('guarded_recovery_runtime') is True:
        identity.update(b'LINNET_N58_GUARDED_RECOVERY_SOURCE\0LINNET_N58_RETURN_ENTRY_ARGUMENT\0')
        identity.update((source/'startup_selection.h').read_bytes())
    for path in [*inputs, source / 'image_entry.S']:
        identity.update(path.name.encode() + b'\0' + path.read_bytes())
    identity.update(chain['compiler']['sha256'].encode())
    if apple_handoff or boot_backup:
        policy = ROOT / 'targets/nano4g-n58s/boot-route.toml'
        image = tomllib.loads(policy.read_text(encoding='utf-8'))['apple_image']
        lines = []
        for macro, key in (('LINNET_APPLE_IMAGE_HASH', 'upstream_allowed_image_sha256'),
                           ('LINNET_APPLE_BODY_HASH', 'decrypted_body_sha256'),
                           ('LINNET_APPLE_BOOT_BLOCK_HASH', 'boot_logical_block_sha256')):
            digest = bytes.fromhex(image[key])
            if len(digest) != 32:
                raise ValueError('Expected an Apple firmware SHA-256')
            lines.append('#define ' + macro + ' {' + ','.join(str(n) for n in digest) + '}')
        header = '\n'.join(lines) + '\n'
        (directory / 'apple_image.h').write_text(header, encoding='ascii')
        identity.update(header.encode('ascii'))
        identity.update((ROOT / 'boot/include/sha256.h').read_bytes())
        identity.update((ROOT / 'boot/src/sha256_compress.inc').read_bytes())
    if boot_backup or sdram:
        from tools.studio.nano4_policy import nand_policy
        header, candidates = nand_policy(ROOT / 'targets/nano4g-n58s/nand.toml')
        (directory / 'nand_policy.h').write_text(header, encoding='ascii')
        identity.update(header.encode('ascii'))
        identity.update((source / 'bch.h').read_bytes())
    if boot_install:
        if first_stage_directory is None:
            raise ValueError('Primary maintenance requires a prepared read-only first-stage image')
        stage_directory = Path(first_stage_directory)
        manifest = stage_directory / 'image.json'
        if manifest.is_symlink() or not 1 <= manifest.stat().st_size <= 65536:
            raise ValueError('Invalid first-stage manifest')
        stage = json.loads(manifest.read_text(encoding='utf-8'))
        if (stage.get('format') != 'linnet-n58-readonly-image-candidate-v1' or
                stage.get('target_id') != 'nano4g-n58s' or
                stage.get('persistent_write_commands') is not False or
                stage.get('bytes') != 0x600 + 0x1c000 + 128 + 702 or
                type(stage.get('packed_bytes')) is not int or not 32 <= stage['packed_bytes'] <= 0xffb0 or
                type(stage.get('prefix_bytes')) is not int or
                not 0x620 <= stage['prefix_bytes'] < stage['certificate_offset'] or
                stage.get('certificate_offset') != 0x1c680 or stage.get('certificate_bytes') != 702 or
                stage['packed_bytes'] != stage['prefix_bytes'] + 702):
            raise ValueError('Invalid read-only first-stage image identity or bounds')
        from tools.link.nano4_dfu import _read
        full = _read(stage_directory / 'monitor.img1', stage['bytes'], stage['sha256'])
        packed = _read(stage_directory / 'monitor.packed', stage['packed_bytes'], stage['packed_sha256'])
        expanded = packed[:stage['prefix_bytes']].ljust(stage['certificate_offset'], b'\0') + packed[stage['prefix_bytes']:]
        if (expanded != full or hashlib.sha256(full[:64]).hexdigest() !=
                'af7f2dcb547bc2b23021023c706a2b092cd5736e34bf7f867fe323fb2af98f65' or
                hashlib.sha256(full.ljust(128 * 1536, b'\0')).hexdigest() != stage['boot_block_logical_sha256']):
            raise ValueError('Packed first stage differs from its exact ROM image')
        lines = []
        for macro, key in (('LINNET_STAGE_IMAGE_HASH', 'sha256'),
                           ('LINNET_STAGE_PACKED_HASH', 'packed_sha256'),
                           ('LINNET_STAGE_BLOCK_HASH', 'boot_block_logical_sha256')):
            lines.append('#define ' + macro + ' {' + ','.join(str(n) for n in bytes.fromhex(stage[key])) + '}')
        for macro, key in (('LINNET_STAGE_IMAGE_BYTES', 'bytes'),
                           ('LINNET_STAGE_PACKED_BYTES', 'packed_bytes'),
                           ('LINNET_STAGE_PREFIX_BYTES', 'prefix_bytes'),
                           ('LINNET_STAGE_CERT_OFFSET', 'certificate_offset')):
            lines.append('#define ' + macro + ' ' + str(stage[key]) + 'u')
        binding_stage=stage.get('installation_template')
        if guarded_previous_directory is not None:
            from tools.link.nano4_recovery_installation import inspect as inspect_recovery
            binding=stage.get('installation_binding')
            if (stage.get('guarded_recovery_source') is not True or stage.get('recovery_only') is not True or
                    not isinstance(binding,dict) or binding.get('format')!='linnet-n58-recovery-installation-v2' or
                    type(binding.get('offset_in_packed')) is not int or binding.get('offset_in_image')!=binding['offset_in_packed'] or
                    not 0<=binding['offset_in_packed']<=stage['prefix_bytes']-256):
                raise ValueError('Guarded replacement requires an exact bound recovery-only INS2 image')
            at=binding['offset_in_packed'];descriptor_bytes=packed[at:at+256]
            guarded_descriptor=inspect_recovery(descriptor_bytes)
            if (not guarded_descriptor['development'] or full[at:at+256]!=descriptor_bytes or
                    guarded_descriptor['installation_id']!=binding.get('installation_id') or
                    guarded_descriptor['sha256']!=binding.get('descriptor_sha256')):
                raise ValueError('Guarded replacement INS2 binding differs from the exact artifact')
            binding_stage=None # Exact bound artifact; no template rebinding.
        if binding_stage is not None:
            from tools.link.nano4_installation import inspect as inspect_installation
            if (not isinstance(binding_stage,dict) or binding_stage.get('format')!='linnet-n58-installation-v1' or
                    binding_stage.get('bytes')!=256 or type(binding_stage.get('offset_in_image')) is not int or
                    type(binding_stage.get('offset_in_packed')) is not int or
                    binding_stage['offset_in_image']!=binding_stage['offset_in_packed'] or
                    not 0<=binding_stage['offset_in_packed']<=stage['prefix_bytes']-256):
                raise ValueError('Invalid prebuilt installation template extent')
            descriptor_bytes=bytes.fromhex(binding_stage.get('descriptor',''))
            descriptor_info=inspect_installation(descriptor_bytes,require_bound=False)
            offset=binding_stage['offset_in_packed']
            if (descriptor_info['bound'] or not descriptor_info['development'] or
                    packed[offset:offset+256]!=descriptor_bytes or full[offset:offset+256]!=descriptor_bytes):
                raise ValueError('Prebuilt maintenance requires the exact unbound template')
            lines.append('#define LINNET_STAGE_INSTALLATION_OFFSET '+str(offset)+'u')
            lines.append('#define LINNET_STAGE_INSTALLATION_IMAGE_OFFSET '+str(offset)+'u')
            lines.append('#define LINNET_STAGE_INSTALLATION_TEMPLATE {'+','.join(str(n) for n in descriptor_bytes)+'}')
            inputs.insert(-1,source/'installation.c')
            for path in (source/'installation.c',source/'installation.h',ROOT/'boot/include/linnet_boot.h',ROOT/'boot/include/linnet_bytes.h'):
                identity.update(path.name.encode()+b'\0'+path.read_bytes())
        header = '\n'.join(lines) + '\n'
        (directory / 'first_stage.h').write_text(header, encoding='ascii')
        identity.update(header.encode('ascii'))
    identity.update(b'LINNET_ARM1176_PHYSICAL_ONLY\0')
    if closed_root_record is not None:
        # This is exact-artifact maintenance, NOT a generic Root/WAL close or
        # a host-provided physical status. Native reads must match every byte
        # of the frozen member frames; any later, OPEN, torn or foreign tail
        # is refused. The separate native-OS proposal binds only unconfirmed
        # slot0 in generation1, before any native namespace has been opened.
        path=Path(closed_root_record)
        if path.is_symlink() or path.stat().st_size!=4096:
            raise ValueError('Invalid initial CLOSED Root artifact')
        root=path.read_bytes();word=lambda at:struct.unpack_from('<I',root,at)[0]
        boot=bytearray(32);boot[:4]=b'BOOT';boot[16:18]=bytes([255,255])
        expected_slots=bytes(136);initial_os_binding=None
        if closed_root_initial_os is not None:
            from tools.inspect.image import inspect as inspect_os
            os_path=Path(closed_root_initial_os)
            if os_path.is_symlink() or not os_path.is_file() or not 192<=os_path.stat().st_size<=0x400000:
                raise ValueError('Invalid initial native OS artifact')
            os_image=os_path.read_bytes();os_info=inspect_os(os_image)
            abi=b'LNN4OSR4'+struct.pack('<4I',1,64,1285,1)+bytes.fromhex(os_info['build_id'])+bytes(8)
            if (os_info['target_id']!='nano4g-n58s' or os_info['profile']!='release' or
                    os_image[128:].count(abi)!=1):
                raise ValueError('Initial proposal requires a native Root-aware OS')
            struct.pack_into('<I',boot,8,1);boot[17]=0
            expected_slots=(struct.pack('<2I',len(os_image),0)+bytes.fromhex(os_info['build_id'])+
                bytes(32)+hashlib.sha256(os_image).digest()+bytes(32))
            initial_os_binding=dict(slot=0,bytes=len(os_image),build_id=os_info['build_id'],
                sha256=hashlib.sha256(os_image).hexdigest(),confirmed=False)
        struct.pack_into('<I',boot,28,zlib.crc32(boot[:28]))
        semantic=hashlib.sha256(b'LNN4SEM4'+root[20:28]+root[32:368]+root[400:720]+root[724:740]+root[788:820]+root[852:1004]+root[1004:1016]).digest()
        if (root[:8]!=b'LNN4JRT4' or (word(8),word(12),word(16),word(20),word(24),word(28))!=(4,1024,1,0,0,4) or
                root[136:168]!=boot or root[168:304]!=expected_slots or root[368:432]!=bytes(64) or
                root[304:336].hex()!=image['upstream_allowed_image_sha256'] or root[1024:]!=b'\xff'*3072 or
                (word(720),word(724),word(740),word(744),word(748),word(752))!=(0,0,1,0,0xffffffff,0) or
                root[884:896]!=bytes(12) or struct.unpack_from('<2I',root,896)!=(1,1) or
                root[1004:1008]!=b'OWN1' or word(1008)!=1 or word(1012) not in (512,4096) or
                root[1016:1020]!=b'\xff'*4 or word(1020)!=zlib.crc32(root[:1020]) or root[820:852]!=semantic):
            raise ValueError('Root differs from the exact canonical initial CLOSED boot proposal')
        digest=hashlib.sha256(root).digest();frames=[]
        for member in range(3):
            frame=bytearray(b'\xff'*1536);frame[:8]=b'LNN4JPG4';struct.pack_into('<4IQ',frame,8,4,1536,member,1024,1)
            frame[32:64]=digest;frame[64:1088]=root[:1024];struct.pack_into('<I',frame,1532,zlib.crc32(frame[:1532]));frames.append(hashlib.sha256(frame).digest())
        header='#define LINNET_CLOSED_ROOT_FRAME_HASHES {'+','.join('{'+','.join(str(n) for n in h)+'}' for h in frames)+'}\n'
        (directory/'closed_root_restore.h').write_text(header,encoding='ascii');identity.update(b'LINNET_N58_INITIAL_CLOSED_ROOT_RESTORE\0'+header.encode('ascii'))
        closed_root_binding=dict(root_sha256=digest.hex(),member_frame_sha256=[h.hex() for h in frames],generation=1,ownership='initial-closed-no-slots',namespace_cleanup=False)
        if initial_os_binding is not None:
            closed_root_binding.update(ownership='initial-closed-proposed-slot0',initial_os=initial_os_binding)
        if guarded_descriptor is not None:
            if (root[336:368].hex()!=stage['sha256'] or
                    root[788:820].hex()!=guarded_descriptor['installation_id'] or
                    root[940:972].hex()!=guarded_descriptor['recovery_build'] or
                    root[972:1004].hex()!=guarded_descriptor['recovery_sha256'] or
                    word(936)!=guarded_descriptor['recovery_bytes']):
                raise ValueError('Initial Root does not name this exact bound recovery bootstrap and R')
            previous_dir=Path(guarded_previous_directory);previous_manifest=previous_dir/'image.json'
            if previous_manifest.is_symlink() or not 1<=previous_manifest.stat().st_size<=65536:
                raise ValueError('Invalid previous development image manifest')
            previous=json.loads(previous_manifest.read_text())
            if (previous.get('format')!='linnet-n58-readonly-image-candidate-v1' or previous.get('target_id')!='nano4g-n58s' or
                    previous.get('development_only') is not True or previous.get('persistent_write_commands') is not False or
                    previous.get('bytes')!=stage['bytes']):
                raise ValueError('Expected exact previous development bootstrap')
            old=_read(previous_dir/'monitor.img1',previous['bytes'],previous['sha256'])
            old_hash=hashlib.sha256(old.ljust(128*1536,b'\0')).digest()
            if old_hash.hex()!=previous['boot_block_logical_sha256']:
                raise ValueError('Previous development bootstrap logical image differs')
            header='#define LINNET_GUARDED_PREVIOUS_BLOCK_HASH {'+','.join(str(n) for n in old_hash)+'}\n'
            (directory/'guarded_replace.h').write_text(header,encoding='ascii')
            identity.update(b'LINNET_N58_GUARDED_PRIMARY_REPLACE\0'+header.encode('ascii'))
            closed_root_binding['guarded_replacement']=dict(previous_image_sha256=previous['sha256'],previous_logical_sha256=old_hash.hex(),descriptor_sha256=guarded_descriptor['sha256'],exact_bound_image=True)
    digest = identity.digest()
    (directory / 'monitor_build.h').write_text(
        '#define LINNET_N58_MONITOR_BUILD {' + ','.join(str(byte) for byte in digest) + '}\n',
        encoding='ascii')
    flags = ['--target=arm-none-eabi', '-mcpu=arm1176jzf-s', '-marm',
             '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
             '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-fno-pic',
             '-Oz', '-Wall', '-Wextra', '-Werror', '-DLINNET_ARM1176_PHYSICAL_ONLY=1',
             '-I' + str(directory)]
    if raw_readout_candidate:flags.append('-DLINNET_N58_RAW_READOUT_V2')
    if boot_trace:
        flags.append('-DLINNET_N58_BOOT_TRACE')
    if native_platform_info:
        flags.extend(['-DLINNET_N58_NATIVE_PLATFORM_INFO', '-I' + str(ROOT)])
    if native_timer:
        flags.append('-DLINNET_N58_NATIVE_TIMER')
    if native_panel:
        flags.append('-DLINNET_N58_NATIVE_PANEL')
    if native_i2c:
        flags.append('-DLINNET_N58_NATIVE_I2C')
    if native_motion:
        flags.append('-DLINNET_N58_NATIVE_MOTION')
    if native_board:
        flags.append('-DLINNET_N58_NATIVE_BOARD')
    if native_boot_screens:
        flags.append('-DLINNET_N58_NATIVE_BOOT_SCREENS')
    if native_irq_info:
        flags.append('-DLINNET_N58_NATIVE_IRQ_INFO')
    if native_display:
        flags.extend(['-DLINNET_N58_NATIVE_DISPLAY', '-I' + str(ROOT / 'boot/include')])
    if apple_handoff:
        flags.extend(['-DLINNET_N58_APPLE_HANDOFF', '-I' + str(ROOT / 'boot/include')])
    if apple_autoboot:
        flags.append('-DLINNET_N58_APPLE_AUTOBOOT')
    if apple_runtime is not None:
        flags.append('-DLINNET_N58_EMBEDDED_APPLE')
    if descriptor is not None:
        flags.append('-DLINNET_N58_INSTALLATION_TEMPLATE')
    if boot_backup:
        flags.extend(['-DLINNET_N58_BOOT_BACKUP', '-I' + str(ROOT / 'boot/include')])
    if boot_source_preflight:
        flags.append('-DLINNET_N58_BOOT_SOURCE_PREFLIGHT')
    if boot_prefix_prepare:
        flags.extend(['-DLINNET_N58_BOOT_PREFIX_PREPARE','-I'+str(ROOT)])
    if boot_restored_cleanup:
        flags.extend(['-DLINNET_N58_RESTORED_APPLE_CLEANUP','-I'+str(ROOT),
                      '-ffunction-sections','-fdata-sections'])
    if boot_initial_cleanup:
        flags.append('-DLINNET_N58_INITIAL_CLOSED_CLEANUP')
    if boot_prefix_restore:
        flags.append('-DLINNET_N58_BOOT_PREFIX_RESTORE')
        if closed_root_binding is not None:flags.append('-DLINNET_N58_INITIAL_CLOSED_ROOT_RESTORE')
        if guarded_descriptor is not None:flags.append('-DLINNET_N58_GUARDED_PRIMARY_REPLACE')
    if boot_install:
        flags.append('-DLINNET_N58_BOOT_INSTALL')
        if binding_stage is not None:
            flags.extend(['-DLINNET_N58_INSTALLATION_BINDING','-I'+str(ROOT)])
    if sdram:
        flags.append('-DLINNET_N58_SDRAM_RUNTIME')
        flags.append('-DLINNET_N58_BCH_FAST')
        if compact_bch_tables:
            flags.append('-DLINNET_N58_COMPACT_BCH_TABLES')
    if volume_autoboot:
        flags.append('-DLINNET_N58_VOLUME_AUTOBOOT')
    if filesystem_autoboot:
        flags.extend(['-DLINNET_N58_FILESYSTEM_AUTOBOOT', '-I' + str(ROOT),
                      '-ffunction-sections', '-fdata-sections'])
    if native_image_reader:
        flags.extend(['-DLINNET_N58_NATIVE_IMAGE_READER', '-I' + str(ROOT / 'boot/include')])
    if development_header:
        flags.extend(['-DLINNET_N58_DEVELOPMENT_BOOT', '-DLINNET_N58_MINIMAL_RECOVERY',
                      '-DLINNET_N58_AUTONOMOUS_RUNTIME', '-I' + str(ROOT)])
    if guarded_startup_display:
        flags.extend(['-DLINNET_N58_GUARDED_STARTUP_DISPLAY','-DLINNET_N58_GUARDED_READONLY_FAT'])
    if guarded_recovery:
        flags.extend(['-DLINNET_N58_GUARDED_RECOVERY_RUNTIME','-DLINNET_N58_BOOT_RAW_SOURCE_CANDIDATE','-flto=thin'])
    if compact_runtime:
        flags.extend(['-DLINNET_N58_COMPACT_LOADER', '-DLINNET_N58_NO_METADATA'])
    if runtime is not None:
        flags.append('-DLINNET_N58_EMBEDDED_SDRAM')
        if compress_runtime:
            flags.append('-DLINNET_N58_COMPRESSED_RUNTIME')
        if 'native-readonly-development-boot' in runtime.get('capabilities', []):
            if apple_runtime is None:raise ValueError('Standalone development boot requires authenticated Apple fallback')
            flags.extend(['-DLINNET_N58_PUBLISH_DEVELOPMENT_RETURN', '-DLINNET_N58_MINIMAL_RECOVERY'])
        if runtime.get('guarded_recovery_runtime') is True:
            flags.extend(['-DLINNET_N58_GUARDED_RECOVERY_SOURCE','-DLINNET_N58_PUBLISH_DEVELOPMENT_RETURN',
                          '-DLINNET_N58_MINIMAL_RECOVERY','-DLINNET_N58_AUTONOMOUS_RUNTIME'])
        flags.extend(['-DLINNET_N58_COMPACT_LOADER', '-ffunction-sections', '-fdata-sections'])
    objects = []
    for path in inputs[:-1]:
        obj = directory / (path.stem + '.o')
        assembler_flags = ['-Wa,-I' + str(directory)] if path.name == 'embedded_runtime.S' else []
        # ARM1176 interworking keeps hardware/entry code in ARM state while
        # format, checksum, FAT and native-view readers use smaller Thumb code.
        # The native-view readers call the separate ARM controller routines;
        # this isolated guarded profile contains no native writer bridge.
        # No disk grammar, memory bound or validation is removed to fit SRAM.
        thumb_libraries={'journal_root.c','recovery_root.c','recovery_root_scan.c','recovery_region.c',
            'recovery_map.c','recovery_scan.c','recovery_installation.c','recovery_load.c','boot_page.c',
            'bch.c','media_page.c','fat32.c','linnet_boot.c','sha256.c','nand_filesystem.c','division.c',
            'nand_volume.c','volume_raw_source.c','native_boot_handoff.c','startup_splash.c',
            'timer.c','lcd_bus.c','lcd.c','i2c.c','board.c'}
        encoding_flags=['-mthumb'] if guarded_recovery and (path.name in thumb_libraries or
            guarded_startup_display and path.name=='guarded_recovery.c') else []
        run([chain['compiler']['path'], *flags, *encoding_flags, *assembler_flags, '-c', path, '-o', obj])
        objects.append(obj)
    run([chain['linker']['path'], '-m', 'armelf', '-T', inputs[-1],
         '--gc-sections', '-o', directory / 'monitor.elf', *objects])
    expected_entry=0x08000000 if sdram else 0x22026000 if apple_handoff else 0x22000050
    if struct.unpack_from('<I',(directory/'monitor.elf').read_bytes(),24)[0]!=expected_entry:
        raise ValueError('Linked first-stage entry moved outside its fixed handoff contract')
    run([chain['objcopy']['path'], '-O', 'binary', directory / 'monitor.elf', directory / 'monitor.bin'])
    payload = (directory / 'monitor.bin').read_bytes()
    if not 32 <= len(payload) <= (0x5000 if apple_handoff else 0xffb0):
        raise ValueError('Nano read-only monitor exceeds its SRAM image window')
    report = dict(format='linnet-n58-sram-monitor-v1', target_id='nano4g-n58s',
                  build_id=digest.hex(), entry_address=0x22000050,
                  bytes=len(payload), sha256=hashlib.sha256(payload).hexdigest(),
                  capabilities=['hello', 'read-bootrom', 'read-registers', 'restart',
                                'verified-monitor-ram-update', 'nand-identify',
                                'read-nand-boot-chunks', 'read-nand-raw-window', 'read-nand-raw-row',
                                'fmi-internal-buffer-roundtrip', 'ram-nand-layout-entry',
                                'ram-apple-handoff-payload', 'read-lcd-identity', 'read-gpio-state',
                                'read-board-i2c-registers', 'read-lcd-status', 'read-memory-controller',
                                'prepare-memory-controller', 'staged-panel-pattern', 'panel-soft-reset', 'temporary-backlight',
                                'read-sdram', 'verified-sdram-staging', 'verified-sdram-fill',
                                'execution-location', 'staged-board-i2c', 'backlight-session-state',
                                'read-memory-pad-state'],
                  persistent_write_commands=False, hardware_verified=False)
    if boot_trace:
        report['capabilities'].append('boot-stage-trace')
        report.update(boot_trace_address=0x2202d000, boot_trace_bytes=256)
    if native_platform_info:
        report['capabilities'].append('read-native-platform-registers')
    if native_timer:
        report['capabilities'].append('native-timer-admission')
    if native_panel:
        report['capabilities'].append('native-panel-admission')
    if native_i2c:
        report['capabilities'].append('native-i2c-register-read')
    if native_motion:
        report['capabilities'].append('native-raw-accelerometer')
    if native_board:
        report['capabilities'].append('native-saved-backlight-and-hold')
    if native_boot_screens:
        report['capabilities'].append('native-portrait-boot-screens')
    if native_irq_info:
        report['capabilities'].append('read-native-irq-controller-identity')
    if native_display:
        report['capabilities'].append('native-display-presentation')
        report.update(display_workspace_address=0x08600000, display_workspace_bytes=0x00050000)
    if not apple_handoff:
        report['sdram_profile'] = 'n58-32mib-apple-104'
        report['capabilities'].append('temporary-accelerometer-sampling')
    if not apple_handoff and not sdram and not boot_backup:
        report['capabilities'].append('verified-sdram-entry')
    if sdram:
        report.update(format='linnet-n58-sdram-monitor-v1', entry_address=0x08000000,
                      resident_window_bytes=65536, stack_region='sram',
                      ecc_workspace_address=0x08010000, ecc_workspace_bytes=65536,
                      volume_workspace_address=0x08020000, volume_workspace_bytes=131072,
                      protected_memory_bytes=262144)
        report['capabilities'].extend(['read-resident-code', 'read-exact-nand-metadata', 'ram-session-binding',
                                       'read-corrected-nand-metadata', 'native-readonly-volume'])
        if compact_bch_tables:
            report['capabilities'].append('compact-bch-workspace-tables')
        if volume_autoboot:
            report['capabilities'].append('automatic-readonly-volume')
        if filesystem_autoboot:
            report['capabilities'].append('automatic-readonly-fat32')
            report.update(filesystem_workspace_address=0x08040000, filesystem_workspace_bytes=65536,
                          protected_memory_bytes=327680)
        if native_image_reader:
            report['capabilities'].append('native-readonly-image-prepare')
            report.update(image_stage_address=0x08800000, image_stage_bytes=0x00400000,
                          image_execution_enabled=False)
    if runtime is not None:
        offset = payload.find(runtime_storage)
        if offset < 0 or offset != payload.rfind(runtime_storage) or offset & 3:
            raise ValueError('The embedded runtime is not uniquely word-aligned in its loader')
        report['embedded_runtime'] = dict(
            build_id=runtime['build_id'], sha256=runtime['sha256'], bytes=runtime['bytes'],
            padded_bytes=len(runtime_code), crc32=f'{zlib.crc32(runtime_code):08x}',
            offset_in_monitor=offset,
            manifest_sha256=hashlib.sha256(runtime_manifest.encode('utf-8')).hexdigest())
        if compress_runtime:
            report['embedded_runtime']['storage'] = dict(format='linnet-lz1',
                bytes=len(runtime_storage), sha256=hashlib.sha256(runtime_storage).hexdigest(),
                crc32=f'{zlib.crc32(runtime_storage):08x}')
            report['capabilities'].append('bounded-runtime-unpack')
        report['capabilities'].extend(['embedded-sdram-runtime', 'read-autoboot-fallback'])
        report['compact_loader'] = True
        if 'native-readonly-development-boot' in runtime.get('capabilities', []):
            omitted = {'read-bootrom','read-registers','read-memory-pad-state','nand-identify',
                       'read-nand-boot-chunks','read-nand-raw-window','read-nand-raw-row',
                       'fmi-internal-buffer-roundtrip','verified-sdram-fill'}
            report['capabilities'] = [c for c in report['capabilities'] if c not in omitted]
            report['minimal_recovery'] = True
    if development_header:
        report.update(development_only=True, development_image=development_image,
                      development_image_execution_enabled=True, durable_boot_state=False)
        omitted = {'read-bootrom','read-registers','nand-identify',
                   'read-nand-boot-chunks','read-nand-raw-window','read-nand-raw-row',
                   'fmi-internal-buffer-roundtrip','verified-sdram-fill','prepare-memory-controller',
                   'verified-sdram-staging','native-readonly-image-prepare','native-readonly-volume'}
        report['capabilities'] = [c for c in report['capabilities'] if c not in omitted]
        report['capabilities'].append('native-readonly-development-boot')
    if runtime is not None or compact_runtime:
        omitted = {'read-lcd-identity', 'read-gpio-state', 'read-board-i2c-registers', 'read-lcd-status',
                   'staged-panel-pattern', 'panel-soft-reset', 'temporary-backlight', 'staged-board-i2c',
                   'backlight-session-state', 'temporary-accelerometer-sampling'}
        if compact_runtime:
            omitted.update(('read-exact-nand-metadata', 'read-corrected-nand-metadata'))
            report['compact_runtime'] = True
        report['capabilities'] = [c for c in report['capabilities'] if c not in omitted]
        if native_panel:
            report['capabilities'].extend(['read-lcd-identity', 'read-lcd-status'])
    if apple_runtime is not None:
        offset = payload.find(apple_storage)
        if offset < 0 or offset != payload.rfind(apple_storage) or offset & 3:
            raise ValueError('The embedded Apple payload is not uniquely word-aligned')
        report['embedded_apple'] = dict(
            build_id=apple_runtime['build_id'], sha256=apple_runtime['sha256'],
            bytes=apple_runtime['bytes'], padded_bytes=len(apple_code),
            crc32=f'{zlib.crc32(apple_code):08x}', offset_in_monitor=offset,
            manifest_sha256=hashlib.sha256(apple_manifest.encode('utf-8')).hexdigest())
        if apple_storage!=apple_code:
            report['embedded_apple']['storage']=dict(format='linnet-lz1',bytes=len(apple_storage),
                sha256=hashlib.sha256(apple_storage).hexdigest(),crc32=f'{zlib.crc32(apple_storage):08x}')
        report['capabilities'].append('hold-switch-apple-boot')
    if descriptor is not None:
        offset=payload.find(descriptor)
        if offset<0 or offset!=payload.rfind(descriptor) or offset&3:
            raise ValueError('Installation template is not uniquely aligned in the first stage')
        report['installation'] = dict(format=('linnet-n58-recovery-installation-v2' if recovery_package_directory is not None
                                             else 'linnet-n58-installation-v1'),bytes=len(descriptor),
            offset_in_monitor=offset,sha256=hashlib.sha256(descriptor).hexdigest(),bound=False)
        report['capabilities'].append('prebuilt-installation-binding')
    if guarded_recovery:
        report.update(guarded_recovery_runtime=True,development_only=True,usb_server=False,
            recovery_only=True,durable_boot_state=False,image_execution_enabled=True,
            capabilities=['guarded-root4-before-fat','exact-INS2-recovery-only-entry',
                          'automatic-readonly-fat32','compact-bch-workspace-tables'])
    if guarded_startup_display:
        report.update(guarded_startup_display=True,guarded_readonly_fat=True,direct_linnet_startup=True,
                      startup_instruction_cache='owned-instruction-only',display_workspace_address=0x08600000,
                      display_workspace_bytes=3840)
        report['capabilities'].append('guarded-startup-display-v1')
    if runtime is not None and runtime.get('guarded_recovery_runtime') is True:
        report.update(guarded_recovery_source=True,development_only=True,recovery_only=True,
            unconditional_Apple_fallback=False,return_entry_argument=0x32524e4c,
            recovery_image={key:recovery_report[key] for key in ('build_id','bytes','sha256','role')})
        report['capabilities'].append('guarded-root4-before-fat-source')
        omitted={'read-bootrom','read-registers','read-memory-pad-state','nand-identify',
            'read-nand-boot-chunks','read-nand-raw-window','read-nand-raw-row','fmi-internal-buffer-roundtrip',
            'verified-sdram-fill','verified-sdram-staging','verified-sdram-entry','prepare-memory-controller','read-memory-controller'}
        report['capabilities']=[c for c in report['capabilities'] if c not in omitted]
        report['minimal_recovery']=True
    if apple_handoff:
        report.update(format='linnet-n58-apple-handoff-v1', entry_address=0x22026000,
                      apple_image_sha256=image['upstream_allowed_image_sha256'],
                      decrypted_body_sha256=image['decrypted_body_sha256'])
        if apple_autoboot:
            report['automatic_apple_entry'] = True
        board_capabilities = {'read-lcd-identity', 'read-gpio-state', 'read-board-i2c-registers',
                              'read-lcd-status', 'read-memory-controller', 'prepare-memory-controller',
                              'staged-panel-pattern', 'panel-soft-reset', 'temporary-backlight', 'read-sdram',
                              'verified-sdram-staging', 'verified-sdram-fill', 'staged-board-i2c',
                              'backlight-session-state', 'read-memory-pad-state'}
        report['capabilities'] = [c for c in report['capabilities'] if c not in board_capabilities]
    if raw_readout_candidate:
        report['capabilities'].append('full-page-staged-readout-v1')
    if boot_source_preflight:
        report.update(boot_source_preflight=True,apple_image_sha256=image['upstream_allowed_image_sha256'],
                      apple_boot_logical_sha256=image['boot_logical_block_sha256'],
                      candidate_chip_families=candidates)
        report['capabilities'].append('read-only-secondary-Apple-source-preflight')
        if boot_prefix_prepare:
            report.update(format='linnet-n58-boot-backup-v1',persistent_write_commands=True,
                          primary_bank_writes=False,physical_block=0,boot_prefix_prepare=True,
                          Root_publication=False,ordinary_installation=False)
            report['capabilities'].append('source-aware-secondary-Apple-prefix-preparation')
    elif boot_backup:
        report.update(format='linnet-n58-boot-backup-v1', persistent_write_commands=True,
                      primary_bank_writes=False, physical_block=0,
                      apple_image_sha256=image['upstream_allowed_image_sha256'],
                      candidate_chip_families=candidates)
        report['capabilities'].extend(['admit-secondary-apple-backup', 'copy-primary-apple-page',
                                       'erase-admitted-secondary-boot-block'])
    if boot_install:
        report.update(format='linnet-n58-boot-install-v1', primary_bank_writes=True,
                      first_stage_sha256=stage['sha256'], packed_sha256=stage['packed_sha256'],
                      first_stage_monitor_build_id=stage['monitor_build_id'],
                      first_stage_boot_block_sha256=stage['boot_block_logical_sha256'])
        report['capabilities'].extend(['pinned-primary-first-stage', 'restore-primary-from-verified-apple-copy'])
        if boot_prefix_restore:
            report['capabilities'].append('restore-Apple-from-authenticated-prefix')
            report['capabilities'].append('preview-canonical-Apple-restore-pages')
            report['boot_prefix_restore']=True
            if closed_root_binding is not None:
                report['closed_root_restore']=closed_root_binding
                report['capabilities'].append('restore-Apple-with-exact-initial-CLOSED-Root')
                if guarded_descriptor is not None:
                    report['guarded_primary_replacement']=closed_root_binding['guarded_replacement']
                    report['capabilities'].append('exact-bound-recovery-first-stage')
        if binding_stage is not None:
            report['installation_template']=binding_stage
            report['capabilities'].append('prebuilt-bound-first-stage-maintenance')
    if boot_initial_cleanup:
        closed_root_binding['namespace_cleanup']=True
        report.update(format='linnet-n58-initial-closed-cleanup-v2',persistent_write_commands=True,
            primary_bank_writes=False,physical_block=0,ordinary_installation=False,
            boot_initial_cleanup=closed_root_binding,media_writes=False,
            target_scope='exact-initial-CLOSED-Root-or-Apple-secondary-boot-blocks',
            canonical_Apple_primary_required=True,all_three_native_preflights_required=True,
            cleanup_status_abi=2)
        report['capabilities'].append('exact-initial-CLOSED-namespace-cleanup')
        report['capabilities'].remove('read-only-secondary-Apple-source-preflight')
        report['capabilities'].append('canonical-primary-and-initial-CLOSED-preflight')
    if boot_restored_cleanup:
        from tools.link.nano4_restored_cleanup import template_report
        report.update(format='linnet-n58-restored-Apple-cleanup-v1',persistent_write_commands=True,
            primary_bank_writes=False,media_writes=False,physical_block=0,ordinary_installation=False,
            canonical_Apple_primary_required=True,all_three_native_preflights_required=True,cleanup_status_abi=3,
            target_scope='exact-bound-restored-Apple-native-secondary-records')
        report['capabilities'].remove('read-only-secondary-Apple-source-preflight')
        report['capabilities'].append('restored-Apple-secondary-namespace-retirement')
        report['restored_cleanup_template']=template_report((directory/'monitor.bin').read_bytes())
    if exact_ecc_tables:
        report['exact_ecc_tables'] = 'nibble-13-26-v1'
    if 'read-registers' in report['capabilities']:
        report['capabilities'].append('read-usb-controller-hardware')
    if 'verified-monitor-ram-update' in report['capabilities']:
        report['capabilities'].append('explicit-cold-monitor-entry')
    (directory / 'monitor.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--apple-handoff', action='store_true')
    mode.add_argument('--boot-backup', action='store_true')
    mode.add_argument('--boot-source-preflight',action='store_true')
    mode.add_argument('--boot-prefix-prepare',action='store_true')
    mode.add_argument('--boot-install', action='store_true')
    mode.add_argument('--sdram', action='store_true')
    parser.add_argument('--first-stage-directory', type=Path)
    parser.add_argument('--boot-prefix-restore',action='store_true')
    parser.add_argument('--embedded-runtime-directory', type=Path)
    parser.add_argument('--compress-runtime', action='store_true',
                        help='Opt in to bounded embedded-runtime compression; requires separate device qualification')
    parser.add_argument('--installation-template', action='store_true')
    parser.add_argument('--guarded-recovery',action='store_true')
    parser.add_argument('--recovery-package-directory',type=Path)
    parser.add_argument('--embedded-apple-directory', type=Path)
    parser.add_argument('--apple-autoboot', action='store_true')
    parser.add_argument('--volume-autoboot', action='store_true')
    parser.add_argument('--filesystem-autoboot', action='store_true')
    parser.add_argument('--compact-runtime', action='store_true')
    parser.add_argument('--compact-bch-tables', action='store_true')
    parser.add_argument('--native-image-reader', action='store_true')
    parser.add_argument('--development-image-directory', type=Path)
    parser.add_argument('--native-platform-info', action='store_true')
    parser.add_argument('--native-timer', action='store_true')
    parser.add_argument('--native-panel', action='store_true')
    parser.add_argument('--native-display', action='store_true')
    parser.add_argument('--native-i2c', action='store_true')
    parser.add_argument('--native-motion', action='store_true')
    parser.add_argument('--native-board', action='store_true')
    parser.add_argument('--native-boot-screens', action='store_true')
    parser.add_argument('--native-irq-info', action='store_true')
    parser.add_argument('--omit-boot-trace', action='store_true',
                        help='Omit startup records for a smaller install candidate; retain USB idle guards')
    args = parser.parse_args()
    print(json.dumps(build(args.output, apple_handoff=args.apple_handoff,
                           boot_backup=args.boot_backup, boot_install=args.boot_install,
                           boot_source_preflight=args.boot_source_preflight,
                           boot_prefix_prepare=args.boot_prefix_prepare,
                           boot_prefix_restore=args.boot_prefix_restore,
                           first_stage_directory=args.first_stage_directory, sdram=args.sdram,
                           embedded_runtime_directory=args.embedded_runtime_directory,
                           compress_runtime=args.compress_runtime,
                           installation_template=args.installation_template,
                           guarded_recovery=args.guarded_recovery,
                           recovery_package_directory=args.recovery_package_directory,
                           embedded_apple_directory=args.embedded_apple_directory,
                           apple_autoboot=args.apple_autoboot, volume_autoboot=args.volume_autoboot,
                           filesystem_autoboot=args.filesystem_autoboot,
                           compact_runtime=args.compact_runtime, boot_trace=not args.omit_boot_trace,
                           compact_bch_tables=args.compact_bch_tables,
                           native_image_reader=args.native_image_reader,
                           development_image_directory=args.development_image_directory,
                           native_platform_info=args.native_platform_info,
                           native_timer=args.native_timer, native_panel=args.native_panel,
                           native_display=args.native_display, native_i2c=args.native_i2c,
                           native_motion=args.native_motion, native_board=args.native_board,
                           native_boot_screens=args.native_boot_screens,
                           native_irq_info=args.native_irq_info), indent=2))
