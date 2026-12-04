"""Reproducible freestanding ARM build, invoked by the sole Linnet CLI."""
import hashlib
import json
import os
from collections import Counter
from concurrent.futures import ThreadPoolExecutor, as_completed
from functools import lru_cache
from pathlib import Path
import re
import shutil
import stat
import struct
import subprocess
import tomllib
import uuid
from tools.inspect.image import pack, inspect, verify_release
from tools.content.game_package import slot_offset, SLOT_BYTES as GAME_SLOT_BYTES
from tools.studio.object_cache import file_stamp as _tool_stamp
from tools.studio.targets import LCD_FORMATS, ROOT, RUNTIME_POLICIES, presentation_defines, resolved_target_spec, target_id

SERVICE_LINK_SOURCES = (
    'services/music/database.c', 'services/music/library.c',
    'services/music/browser.c', 'services/music/search.c',
    'services/music/queue.c', 'services/music/queue_view.c',
)

def run(args):
    result = subprocess.run([str(a) for a in args], cwd=ROOT, text=True, encoding="utf-8",
                            capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
    if result.returncode:
        raise RuntimeError(f"command failed: {' '.join(map(str, args))}\n{result.stdout}{result.stderr}")
    return result.stdout.strip()

@lru_cache(maxsize=16)
def _tool_version(executable, resolved, stamp):
    return run([executable, "--version"])


@lru_cache(maxsize=16)
def _tool_digest(resolved, stamp):
    with Path(resolved).open('rb') as reader:
        before = _tool_stamp(os.fstat(reader.fileno()))
        if before != stamp:
            raise RuntimeError(f"toolchain changed while fingerprinting: {resolved}")
        checksum = hashlib.file_digest(reader, 'sha256').hexdigest()
        if _tool_stamp(os.fstat(reader.fileno())) != before:
            raise RuntimeError(f"toolchain changed while fingerprinting: {resolved}")
    return checksum


def toolchain():
    spec = tomllib.loads((ROOT / "config/toolchain.toml").read_text())["toolchain"]
    result = {}
    from tools.studio.toolchain_setup import tool_directory
    directory = tool_directory(spec)
    for name in ("compiler", "linker", "objcopy", "nm"):
        executable = shutil.which(spec[name], path=str(directory)) if directory else shutil.which(spec[name])
        if executable is None:
            raise RuntimeError(f"missing {spec[name]}; install LLVM {spec['version']} (Windows: python linnet setup)")
        resolved = Path(executable).resolve(strict=True)
        stamp = _tool_stamp(resolved.stat())
        version = _tool_version(executable, str(resolved), stamp)
        if not re.search(r"\b" + re.escape(spec["version"]) + r"\b", version):
            raise RuntimeError(f"toolchain pin mismatch: {version}; expected {spec['version']}")
        checksum = _tool_digest(str(resolved), stamp)
        if Path(executable).resolve(strict=True) != resolved or _tool_stamp(resolved.stat()) != stamp:
            raise RuntimeError(f"toolchain changed while fingerprinting: {executable}")
        result[name] = dict(path=executable, version=version, sha256=checksum)
    return result

def source_paths(*, with_sizes=False):
    """Prune generated trees before descent; sort only source inputs."""
    excluded = {".git", "out", "__pycache__", ".venv",
                ".ruff_cache", ".pytest_cache", ".mypy_cache", ".codex-remote-attachments"}
    paths = []
    def fail(error):
        raise error
    for directory, directories, files in os.walk(ROOT, onerror=fail, followlinks=False):
        directories[:] = [name for name in directories if name not in excluded]
        for name in files:
            if name in excluded or Path(name).suffix == '.pyc':
                continue
            path = Path(directory) / name
            try:
                info = path.stat()
            except OSError:
                continue
            if stat.S_ISREG(info.st_mode):
                paths.append((path, info.st_size))
    paths.sort(key=lambda item: item[0])
    return paths if with_sizes else [path for path, _ in paths]

def source_identity(configuration, chain, source_inventory=None):
    digest = hashlib.sha256()
    for path, size in source_paths(with_sizes=True):
        if source_inventory is not None:
            source_inventory.append(path)
        name = path.relative_to(ROOT).as_posix().encode()
        digest.update(struct.pack("<I", len(name)))
        digest.update(name)
        with path.open("rb") as reader:
            before = os.fstat(reader.fileno())
            if before.st_size != size:
                raise RuntimeError(f"Source changed during build identity calculation: {path}")
            digest.update(struct.pack("<Q", before.st_size))
            if size <= 1024 * 1024:
                data = reader.read(before.st_size + 1)
                digest.update(data)
                counted = len(data)
            else:
                counted = 0
                while chunk := reader.read(1024 * 1024):
                    digest.update(chunk)
                    counted += len(chunk)
            after = os.fstat(reader.fileno())
            if counted != before.st_size or (after.st_size, after.st_mtime_ns, after.st_ctime_ns) != (before.st_size, before.st_mtime_ns, before.st_ctime_ns):
                raise RuntimeError(f"Source changed during build identity calculation: {path}")
    digest.update(json.dumps(configuration, sort_keys=True).encode())
    digest.update(json.dumps({k: {field: v[field] for field in ('version', 'sha256')} for k, v in chain.items()}, sort_keys=True).encode())
    return digest.hexdigest()

def memory_budget(sections, spec, resident_limit):
    """Report linked placement and separate manifest reservations, not a sum of lifetimes."""
    base = spec['load_address']
    capacity = spec['os_capacity_bytes']
    slot = [item for item in sections if item['name'] == '.game_slot']
    if slot:resident_limit=min(resident_limit,slot_offset(spec))
    resident = [item for item in sections if base <= item['address'] < base + capacity and item['name'] != '.game_slot']
    extent = max((item['address'] + item['bytes'] - base for item in resident), default=0)
    artwork = [item for item in sections if item['name'] in
               ('.cover_low', '.cover_high', '.cover_catalog')]
    stage = [item for item in sections if item['name'] in ('.update_staging', '.dev_staging')]
    snapshot = [item for item in sections if item['name'] in ('.dev_snapshot', '.recovery_native')]
    retained = [item for item in sections if spec['mailbox_address'] <= item['address'] <
                spec['mailbox_address'] + spec['mailbox_bytes']]
    return dict(
        basis='linked sections and manifest reservations; runtime high-water is not measured',
        game_overlay=dict(reserved_bytes=sum(item['bytes'] for item in slot),
                          address=slot[0]['address'] if slot else None,
                          active_package_bytes='Reported separately by game loader; reservation is not heap'),
        resident=dict(address=base, capacity_bytes=slot_offset(spec) if slot else capacity, limit_bytes=resident_limit,
                      linked_extent_bytes=extent, headroom_bytes=resident_limit - extent,
                      linked_section_bytes=sum(item['bytes'] for item in resident),
                      stack_bytes=sum(item['bytes'] for item in resident if item['name'] == '.stacks')),
        artwork=dict(linked_section_bytes=sum(item['bytes'] for item in artwork),
                     sections={item['name']: item['bytes'] for item in artwork}),
        staging=dict(address=spec['stage_address'], capacity_bytes=spec['stage_bytes'],
                     linked_section_bytes=sum(item['bytes'] for item in stage)),
        recovery=dict(address=spec['recovery_snapshot_address'],
                      capacity_bytes=spec['recovery_snapshot_bytes'],
                      linked_section_bytes=sum(item['bytes'] for item in snapshot)),
        retained=dict(address=spec['mailbox_address'], capacity_bytes=spec['mailbox_bytes'],
                      linked_section_bytes=sum(item['bytes'] for item in retained)),
        audio_dma=dict(linked_section_bytes=sum(item['bytes'] for item in sections
                                               if item['name']=='.dram.audio')))

def build(profile, target, verify=False, kind="os", probe="frame", device_serial="", system_config=None,
          boot_selector="none", jobs=2, link_optimization="none", portable_serial=False, bringup=False,
          rtc_write_candidate=False, clock_measure_candidate=False, free_audit_candidate=False,
          recovery_candidate=False, boot_settings_images=None, boot_settings_program_candidate=False,
          boot_settings_interrupt_candidate=False,root_prepare_package=None,root_program_candidate=False,
          recovery_write_candidate=False,audio_candidate=False,link_candidate=False,native_storage_candidate=False,
          standalone_candidate=False,root_initial_os=None,recovery_link_candidate=False,maintenance_candidate=False,
          maintenance_retire_root=None,maintenance_cold_cache=False,recovery_update=None,initial_quarantine=None,
          recovery_pair_role=None,initial_verified_remap_candidate=False,initial_relocation_plan_candidate=False,
          initial_commission_candidate=False,closed_gc_candidate=False,closed_gc_fallback=None):
    target = target_id(target)
    spec = resolved_target_spec(target)
    if spec.get("firmware_source_blocker"):
        raise ValueError(spec["firmware_source_blocker"])
    native_developer = native_storage_candidate and profile == 'dev'
    if type(initial_verified_remap_candidate) is not bool or (initial_verified_remap_candidate and
            (not bringup or target!='nano4g-n58s' or (profile!='release' and not native_developer) or
             not (recovery_candidate or root_prepare_package is not None or native_storage_candidate))):
        raise ValueError('Verified-remap policy requires an explicit native Nano Recovery, OS or preparation role')
    if type(initial_relocation_plan_candidate) is not bool or (initial_relocation_plan_candidate and
            (root_prepare_package is None or root_program_candidate or not initial_verified_remap_candidate)):
        raise ValueError('Relocation-plan observation requires an isolated read-only remap preparation role')
    if type(initial_commission_candidate) is not bool or (initial_commission_candidate and
            (not initial_relocation_plan_candidate or root_program_candidate or native_storage_candidate or
             recovery_candidate or link_candidate or audio_candidate or kind!='os')):
        raise ValueError('Fixed commissioning requires an isolated native initial-plan role without Root or ordinary media writes')
    retirement=maintenance_retire_root is not None
    if retirement and (not isinstance(maintenance_retire_root,str) or
            len(maintenance_retire_root)!=64 or
            any(c not in '0123456789abcdef' for c in maintenance_retire_root) or
            maintenance_retire_root in ('0'*64,'f'*64) or not maintenance_candidate):
        raise ValueError('Select an exact Root digest for the isolated metadata retirement owner')
    if type(maintenance_candidate) is not bool or (maintenance_candidate and
            (not bringup or target!='nano4g-n58s' or kind!='boot' or profile!='release' or
             not recovery_candidate or recovery_write_candidate!=retirement or standalone_candidate or
             recovery_link_candidate or native_storage_candidate or link_candidate or
             root_prepare_package is not None or boot_settings_images is not None or rtc_write_candidate)):
        raise ValueError('RAM maintenance requires its isolated native Nano recovery Boot role')
    if type(maintenance_cold_cache) is not bool or (maintenance_cold_cache and
            (not maintenance_candidate or retirement)):
        raise ValueError('Cold recovery cache requires the isolated read-only RAM maintenance role')
    if type(recovery_link_candidate) is not bool or (recovery_link_candidate and
            (not bringup or target!='nano4g-n58s' or kind!='boot' or profile!='release' or
             not recovery_candidate or not recovery_write_candidate or not standalone_candidate or link_candidate)):
        raise ValueError('Recovery Link requires the explicit standalone native Nano recovery Boot')
    if type(native_storage_candidate) is not bool or (native_storage_candidate and
            (not bringup or target!='nano4g-n58s' or kind!='os' or profile not in ('release','dev') or
             recovery_candidate or recovery_write_candidate or not link_candidate)):
        raise ValueError('Native storage candidate requires an explicit User or Developer Nano Link OS')
    if type(standalone_candidate) is not bool or (standalone_candidate and
            (not recovery_candidate or not recovery_write_candidate or profile!='release')):
        raise ValueError('Standalone candidate requires the explicit writable native recovery Boot')
    if recovery_pair_role is not None and (recovery_pair_role not in ('fallback','paired') or
            not standalone_candidate or not recovery_link_candidate):
        raise ValueError('A Recovery pair role requires a standalone native Nano Recovery Link build')
    if type(closed_gc_candidate) is not bool or (closed_gc_candidate and
            (recovery_pair_role not in ('fallback','paired') or not standalone_candidate or not recovery_link_candidate)):
        raise ValueError('Closed collection requires an explicit standalone Nano Recovery pair role')
    closed_gc_fallback_sha = None
    if closed_gc_fallback is not None:
        if not closed_gc_candidate or recovery_pair_role != 'paired':
            raise ValueError('A closed collection fallback binding requires paired Recovery')
        from tools.studio.nano4_recovery_package import load as load_closed_fallback
        fallback_report, fallback_image = load_closed_fallback(closed_gc_fallback)
        feature = b'LNN4CGC1' + struct.pack('<6I', 1, 32, 1285, 3, 0, 0)
        if not fallback_report.get('native_boot_candidate') or fallback_image.count(feature) != 1:
            raise ValueError('Closed collection requires an immutable fallback with matching cold-resume support')
        closed_gc_fallback_sha = fallback_report['sha256']
    elif closed_gc_candidate and recovery_pair_role == 'paired':
        raise ValueError('Paired closed collection requires the exact capable immutable fallback')
    if root_initial_os is not None and root_prepare_package is None:
        raise ValueError('Initial OS binding requires native Root preparation')
    if type(link_candidate) is not bool or (link_candidate and
            (not bringup or target!='nano4g-n58s' or kind!='os')):
        raise ValueError('Native Link candidate requires an explicit Nano bring-up OS')
    if type(audio_candidate) is not bool or (audio_candidate and
            (not bringup or target!='nano4g-n58s' or kind!='os')):
        raise ValueError('Audio candidate requires an explicit native Nano bring-up OS')
    settings_binding = None
    root_binding=None
    if type(root_program_candidate) is not bool or (root_program_candidate and root_prepare_package is None):
        raise ValueError('Initial Root publication requires the exact native preparation package')
    if root_prepare_package is not None:
        if (not bringup or target!='nano4g-n58s' or kind!='os' or recovery_candidate or boot_settings_images is not None or
                not isinstance(root_prepare_package,(tuple,list)) or len(root_prepare_package)!=4):
            raise ValueError('Root preparation requires an isolated read-only native Nano OS and exact prebuilt recovery artifacts')
        from tools.link.nano4_dfu import _candidate_image
        from tools.studio.nano4_recovery_package import load as load_recovery
        from tools.link.nano4_recovery_installation import inspect as inspect_installation
        from tools.link.nano4_apple_image import authenticate
        loader_dir,image_dir,current_dir,apple_path=map(Path,root_prepare_package)
        loader,desired_report,desired=_candidate_image(loader_dir,image_dir)
        if not loader.get('guarded_recovery_source') or loader.get('recovery_only') is not True:
            raise ValueError('Expected the explicit Root4-before-FAT recovery-only prebuilt loader')
        current_manifest=current_dir/'image.json';current_path=current_dir/'monitor.img1'
        for path,limit in ((current_manifest,65536),(current_path,0x25200),(apple_path,0x25200)):
            if path.is_symlink() or not path.is_file() or not 1<=path.stat().st_size<=limit:
                raise ValueError('Invalid Root preparation artifact bounds')
        current_report=json.loads(current_manifest.read_text());current=current_path.read_bytes();apple=apple_path.read_bytes()
        if (current_report.get('format')!='linnet-n58-readonly-image-candidate-v1' or
                current_report.get('target_id')!=target or current_report.get('development_only') is not True or
                current_report.get('sha256')!=hashlib.sha256(current).hexdigest() or current_report.get('bytes')!=len(current)):
            raise ValueError('Expected the exact installed development bootstrap artifact')
        auth=authenticate(apple);recovery_report,recovery_image=load_recovery(loader_dir/'recovery')
        source_bytes=(loader_dir/'monitor.bin').read_bytes();at=loader['installation']['offset_in_monitor'];descriptor=source_bytes[at:at+256]
        installation=inspect_installation(descriptor)
        if (not auth['apple_signature_verified'] or not auth['published_installer_hash_match'] or
                auth['sha256']!=installation['apple_sha256'] or recovery_report['sha256']!=installation['recovery_sha256'] or
                recovery_report['build_id']!=installation['recovery_build'] or len(recovery_image)!=installation['recovery_bytes']):
            raise ValueError('Root artifacts differ from the exact immutable recovery binding')
        root_binding=dict(current_sha256=hashlib.sha256(current).hexdigest(),current_bytes=len(current),
            desired_sha256=hashlib.sha256(desired).hexdigest(),desired_bytes=len(desired),apple_bytes=len(apple),
            installation=descriptor.hex(),recovery_build_id=recovery_report['build_id'],
            recovery_sha256=recovery_report['sha256'],write_authority=root_program_candidate,ordinary_installation=False)
        if root_initial_os is not None:
            initial_path=Path(root_initial_os)
            initial_manifest=initial_path.with_suffix('.json')
            if (initial_path.is_symlink() or not initial_path.is_file() or not 192<=initial_path.stat().st_size<=0x400000 or
                    initial_manifest.is_symlink() or not initial_manifest.is_file() or
                    not 1<=initial_manifest.stat().st_size<=8*1024*1024):
                raise ValueError('Initial native OS requires its exact built LNOS and receipt')
            initial=initial_path.read_bytes();initial_info=inspect(initial)
            initial_report=json.loads(initial_manifest.read_text())
            abi=b'LNN4OSR4'+struct.pack('<4I',1,64,1285,1)+bytes.fromhex(initial_info['build_id'])+bytes(8)
            if (initial_info['target_id']!=target or initial_info['profile']!='release' or
                    initial_report.get('bringup_only') is not True or initial_report.get('native_storage_candidate') is not True or
                    initial_report.get('build_id')!=initial_info['build_id'] or
                    initial_report.get('native_link_image_sha256')!=hashlib.sha256(initial).hexdigest() or
                    initial[128:].count(abi)!=1 or recovery_report.get('native_boot_candidate') is not True):
                raise ValueError('Initial OS and native standalone recovery package do not match their roles')
            root_binding['initial_os']=dict(bytes=len(initial),sha256=hashlib.sha256(initial).hexdigest(),
                build_id=initial_info['build_id'],hardware_qualified=False)
        free_audit_candidate=True
    if type(boot_settings_interrupt_candidate) is not bool or (boot_settings_interrupt_candidate and not boot_settings_program_candidate):
        raise ValueError('Write interruption requires the explicitly gated native settings publication candidate')
    if type(boot_settings_program_candidate) is not bool or (boot_settings_program_candidate and boot_settings_images is None):
        raise ValueError('Boot page publication requires the explicit artifact-bound settings candidate')
    if boot_settings_images is not None:
        if (not bringup or target != 'nano4g-n58s' or kind != 'os' or
                not isinstance(boot_settings_images, (tuple, list)) or len(boot_settings_images) != 2):
            raise ValueError('Boot settings admission requires an explicit native Nano OS and two artifact paths')
        from tools.link.nano4_apple_image import authenticate
        from tools.link.nano4_image import encode_boot_block
        primary_dir, apple_path = map(Path, boot_settings_images)
        primary_manifest = primary_dir / 'image.json'
        primary_path = primary_dir / 'monitor.img1'
        for path, limit in ((primary_manifest, 65536), (primary_path, 1536 + 0x24c00),
                            (apple_path, 1536 + 0x24c00)):
            if path.is_symlink() or not path.is_file() or not 1 <= path.stat().st_size <= limit:
                raise ValueError('Invalid pinned boot settings artifact')
        manifest = json.loads(primary_manifest.read_text(encoding='utf-8'))
        primary, apple = primary_path.read_bytes(), apple_path.read_bytes()
        if (manifest.get('format') != 'linnet-n58-readonly-image-candidate-v1' or
                manifest.get('target_id') != target or manifest.get('development_only') is not True or
                manifest.get('bytes') != len(primary) or manifest.get('sha256') != hashlib.sha256(primary).hexdigest()):
            raise ValueError('Boot settings requires the exact explicitly marked development bootstrap')
        authentication = authenticate(apple)
        if not authentication['apple_signature_verified'] or not authentication['published_installer_hash_match']:
            raise ValueError('Boot settings requires authenticated original Apple recovery')
        # Artifact hashes, not attached-unit identifiers or captured NAND maps.
        settings_binding = dict(physical_bytes=4314, primary_image_sha256=manifest['sha256'],
            apple_image_sha256=authentication['sha256'], program_enabled=boot_settings_program_candidate,
            write_qualified=False, media_writes=False, erase_enabled=False,
            interruption_candidate=boot_settings_interrupt_candidate)
        for name, image in (('primary', primary), ('apple', apple)):
            raw = encode_boot_block(image, page_bytes=4096, spare_bytes=218, pages_per_block=128)
            settings_binding[name + '_block_sha256'] = hashlib.sha256(raw).hexdigest()
        free_audit_candidate = True
    if type(recovery_candidate) is not bool or (recovery_candidate and
            (not bringup or target != 'nano4g-n58s' or kind != 'boot')):
        raise ValueError('Recovery candidate requires an explicit native Nano bring-up Boot')
    if type(recovery_write_candidate) is not bool or (recovery_write_candidate and not recovery_candidate):
        raise ValueError('First-lease writes require the explicit native recovery Boot candidate')
    if type(rtc_write_candidate) is not bool or (rtc_write_candidate and
            (not bringup or target != 'nano4g-n58s' or kind != 'os')):
        raise ValueError('RTC write candidate requires an explicit native Nano bring-up OS')
    if type(clock_measure_candidate) is not bool or (clock_measure_candidate and
            (not bringup or target != 'nano4g-n58s' or kind != 'os')):
        raise ValueError('Clock measurement candidate requires an explicit native Nano bring-up OS')
    if type(free_audit_candidate) is not bool or (free_audit_candidate and
            (not bringup or target != 'nano4g-n58s' or kind != 'os')):
        raise ValueError('Free-block audit candidate requires an explicit native Nano bring-up OS')
    if bringup and (target != 'nano4g-n58s' or (profile != 'release' and not native_developer) or probe != 'frame' or
                    device_serial or portable_serial or boot_selector != 'none'):
        raise ValueError('Native bring-up requires Nano 4G, no serial binding or selector, and a supported profile')
    if (not bringup and target == 'nano4g-n58s' and kind == 'os' and profile == 'release'
            and probe == 'frame' and not device_serial and not portable_serial and boot_selector == 'none'):
        bringup = audio_candidate = link_candidate = native_storage_candidate = True
        rtc_write_candidate = True
    if not spec["build_enabled"] and not bringup:
        raise ValueError(f"{target}: {spec['bringup_blocker']}")
    if system_config is None and target=="nano4g-n58s" and root_prepare_package is not None:
        system_config="targets/nano4g-n58s/preparation.toml"
    if system_config is None and (ROOT / "targets" / target / "system.toml").is_file():
        system_config = f"targets/{target}/system.toml"
    if profile not in ("release", "dev", "trace"):
        raise ValueError("profile must be release, dev or trace")
    if portable_serial and profile != 'dev':
        raise ValueError('Portable USB serial requires a developer build')
    if kind not in ("os", "boot"):
        raise ValueError("image kind must be os or boot")
    if probe not in ("frame", "crash", "hang"):
        raise ValueError("probe must be frame, crash or hang")
    if profile == "release" and probe != "frame":
        raise ValueError("deliberate crash probes require dev or trace")
    if device_serial and not re.fullmatch(r"[A-Za-z0-9-]{1,32}", device_serial):
        raise ValueError("device serial must be 1..32 letters, digits or hyphens")
    if profile != "release" and not device_serial and not native_developer:
        raise ValueError("development USB requires --device-serial from physical device enumeration")
    if boot_selector not in ("none", "rockbox"):
        raise ValueError("boot selector must be none or rockbox")
    if kind != "boot" and boot_selector != "none":
        raise ValueError("a startup selector is valid only for Boot images")
    if type(jobs) is not int or not 1 <= jobs <= 4:
        raise ValueError("build jobs must be an integer from 1 to 4")
    if link_optimization not in ('none', 'services-size', 'services-thin-lto'):
        raise ValueError('link optimization must be none, services-size or services-thin-lto')
    if link_optimization != 'none' and (target != 'video5g-m25' or kind != 'os'):
        raise ValueError('service link optimization requires a video5g-m25 OS image')
    service_sources = SERVICE_LINK_SOURCES if link_optimization != 'none' else ()
    service_flags = ['-Oz'] if service_sources else []
    lto_link_flags = []
    if link_optimization == 'services-thin-lto':
        service_flags += ['-flto=thin']
        lto_link_flags = ['--lto-O1', f'--thinlto-jobs={jobs}']
    chain = toolchain()
    configuration = dict(profile=profile, target_id=target, kind=kind,
                          probe=probe, device_serial=device_serial)
    if recovery_pair_role is not None:
        configuration['native_recovery_pair_role'] = recovery_pair_role
    if closed_gc_candidate:
        configuration['native_closed_root_collection_candidate'] = True
        configuration['native_closed_root_collection_hardware_qualified'] = False
        if closed_gc_fallback_sha is not None:
            configuration['native_closed_root_collection_fallback_sha256'] = closed_gc_fallback_sha
    recovery_update_wire = None
    if recovery_update is not None:
        if not native_storage_candidate or not isinstance(recovery_update, (tuple, list)) or len(recovery_update) != 2:
            raise ValueError('Recovery updates require a native Nano OS and two Recovery packages')
        from tools.studio.nano4_native_update import recovery_record
        recovery_update_wire = recovery_record(*recovery_update)
        configuration['native_recovery_update'] = hashlib.sha256(recovery_update_wire).hexdigest()
    quarantine_record = None
    device_vfl = (target == 'nano4g-n58s' and bringup and
                  (native_storage_candidate or recovery_pair_role is not None) and
                  not initial_verified_remap_candidate and initial_quarantine is None)
    if target == 'nano4g-n58s' and bringup:
        from tools.studio.nano4_initial_quarantine import load as load_quarantine, extract as extract_quarantine
        candidates = []
        if initial_quarantine is not None:
            candidates.append(load_quarantine(initial_quarantine))
        if recovery_update_wire is not None:
            embedded = extract_quarantine(recovery_update_wire)
            if initial_quarantine is not None and embedded != candidates[0]:
                raise ValueError('Nano OS exclusion requires the matching paired Recovery policy')
            if embedded is not None:
                candidates.append(embedded)
        if root_prepare_package is not None:
            fallback_policy = extract_quarantine(recovery_image)
            if initial_quarantine is not None and fallback_policy != candidates[0]:
                raise ValueError('Root preparation exclusion differs from its immutable Recovery')
            if fallback_policy is not None:
                candidates.append(fallback_policy)
        if root_initial_os is not None:
            embedded = extract_quarantine(initial)
            if embedded != fallback_policy:
                raise ValueError('Initial OS and immutable Recovery storage exclusions differ')
            if embedded is not None:
                candidates.append(embedded)
        if candidates:
            if initial_quarantine is None:
                raise ValueError('Nano build inputs contain a device-bound NAND policy. Select device-independent inputs.')
            if any(candidate != candidates[0] for candidate in candidates):
                raise ValueError('Nano build and embedded Recovery quarantine candidates disagree')
            quarantine_record = candidates[0]
            configuration['initial_quarantine_candidate_sha256'] = hashlib.sha256(quarantine_record).hexdigest()
    elif initial_quarantine is not None:
        raise ValueError('Quarantine candidates require an explicit native Nano bring-up build')
    if initial_verified_remap_candidate and quarantine_record is None:
        raise ValueError('Verified-remap policy requires the exact immutable quarantine candidate')
    if target=='nano4g-n58s' and bringup:
        from tools.studio.nano4_initial_quarantine import admission_mode
        selected_mode='device-vfl' if device_vfl else 'verified-remap-only' if initial_verified_remap_candidate else 'control-only'
        if recovery_update_wire is not None and admission_mode(recovery_update_wire[96:])!=selected_mode:
            raise ValueError('Nano OS admission mode differs from its paired Recovery')
        if root_prepare_package is not None:
            if admission_mode(recovery_image)!=selected_mode:
                raise ValueError('Native preparation admission mode differs from immutable Recovery')
            if root_initial_os is not None and admission_mode(initial,paired=True)!=selected_mode:
                raise ValueError('Initial OS admission mode differs from native preparation')
        if device_vfl or initial_verified_remap_candidate:
            if initial_verified_remap_candidate and native_storage_candidate and recovery_update_wire is None:
                raise ValueError('Verified-remap OS requires its matching fallback and paired Recovery')
            configuration['initial_quarantine_admission_mode']=selected_mode
    if bringup:
        configuration['bringup_only'] = True
        configuration['native_usb_protocol'] = 30
        configuration['native_rtc_write_candidate'] = rtc_write_candidate
        configuration['native_audio_candidate'] = audio_candidate
        configuration['native_link_candidate'] = link_candidate
        configuration['native_recovery_link_candidate'] = recovery_link_candidate
        if maintenance_candidate:
            configuration['native_maintenance_candidate']=True
            configuration['native_maintenance_role']='retire-corrected-head' if retirement else 'read-only-current-namespace'
            configuration['native_maintenance_persistent_writes']=retirement
            configuration['native_recovery_write_candidate']=recovery_write_candidate
            configuration['native_maintenance_installed_recovery_unchanged']=True
            configuration['native_maintenance_control_audit']=True
            configuration['native_maintenance_data_index']=True
            configuration['native_maintenance_media_read']=True
            configuration['native_maintenance_physical_read']=not retirement
            configuration['native_maintenance_lease_export']=True
            configuration['native_maintenance_root_export']=True
            if maintenance_cold_cache:configuration['native_maintenance_cold_recovery_cache']=True
            if retirement:configuration['native_maintenance_retire_root_sha256']=maintenance_retire_root
        configuration['native_storage_candidate'] = native_storage_candidate
        if native_storage_candidate:
            configuration['native_storage_hardware_qualified']=False
            configuration['native_storage_boot_admission']='Root4-selected executing-image proof and fresh native recovery'
            configuration['native_storage_ram_link_boot_allowed']=False
        configuration['native_codec_cpu_workspace']=dict(address=0x09500000,bytes=0x00300000,
            cache='normal-writeback',executable=False,dma=False)
        if recovery_write_candidate or native_storage_candidate:
            configuration['native_root_gc_prefix_workspace']=dict(address=0x09310000,bytes=0x00025200,
                cache='normal-uncached',executable=False,dma=False)
        if link_candidate or recovery_link_candidate:
            configuration['native_link_transport']='apple-control-setup-word-v1'
            configuration['native_link_durable_write_authority']=False
        if audio_candidate:
            configuration['native_audio_hardware_qualified'] = False
            configuration['native_audio_profile'] = 'N58 CS42L58 board revision 0x69; OSC0/4; PL080 channel0'
        configuration['native_clock_measure_candidate'] = clock_measure_candidate
        configuration['native_free_audit_candidate'] = free_audit_candidate or recovery_candidate or native_storage_candidate
        configuration['native_factory_audit_candidate'] = free_audit_candidate or recovery_candidate or native_storage_candidate
        configuration['native_recovery_candidate'] = recovery_candidate
        configuration['native_standalone_boot_candidate'] = standalone_candidate
        if standalone_candidate:
            configuration['native_standalone_hardware_qualified'] = False
        if recovery_write_candidate:
            configuration['native_first_lease_bootstrap_candidate'] = True
        if settings_binding is not None:
            configuration['native_boot_settings_candidate'] = settings_binding
        if root_binding is not None:
            configuration['native_root_prepare_candidate']=root_binding
            configuration['native_initial_parameter_binding_format']='LNN4IPP1'
            configuration['native_usb_protocol']=33 if initial_commission_candidate else 32 if initial_relocation_plan_candidate else 31
            if initial_relocation_plan_candidate:
                configuration['native_initial_relocation_plan']=dict(read_only=True,write_authority=False,format=1)
            if initial_commission_candidate:
                configuration['native_initial_commission']=dict(format=1,fixed_native_operation=True,
                    host_plan_import=False,Root_publication=False,hardware_qualified=False)
        if recovery_candidate:
            configuration['native_usb_role'] = 'recovery-candidate'
            configuration['native_usb_recovery_capability_abi'] = 2 if recovery_write_candidate else 1
            configuration['recovery_write_authority'] = recovery_write_candidate
            if recovery_write_candidate:
                configuration['native_boot_record_gc_candidate']=True
                configuration['native_boot_record_gc_hardware_qualified']=False
                configuration['native_media_pin_preserving_merge_candidate']=True
                configuration['native_full_pool_budget_required']=standalone_candidate
                configuration['native_initial_rollback_audit_candidate'] = True
                configuration['native_initial_close_integration_candidate'] = True
                configuration['native_cold_close_repair_candidate'] = True
                configuration['native_initial_root_repair_candidate'] = True
                configuration['native_recovery_capture_candidate'] = True
                configuration['native_closed_open_publication_candidate'] = True
                configuration['native_recovered_initial_activation_candidate'] = True
                configuration['native_cold_first_active_repair_candidate'] = True
                configuration['native_mutated_active_root_repair_candidate'] = True
                configuration['native_media_request_candidate'] = True
                configuration['native_media_request_hardware_qualified'] = False
                configuration['native_media_rotation_candidate'] = True
                configuration['native_filesystem_adapter_candidate'] = True
                configuration['native_media_evacuation_candidate'] = True
                configuration['native_update_staging_candidate'] = True
                configuration['native_update_offer_candidate'] = True
                configuration['native_system_files_candidate'] = True
                configuration['native_boot_slot_reader_candidate'] = True
                configuration['native_boot_attempt_candidate'] = True
                configuration['native_boot_reset_candidate'] = True
                configuration['native_update_hardware_qualified'] = False
                configuration['native_cold_close_repair_qualified'] = False
                configuration['recovery_write_scope'] = ('Native CLOSED-to-INITIAL MAP/INIT/OPEN, first lease/close, recovered INITIAL-to-ACTIVE, same-digest Root repair, ACTIVE block READ/WRITE/FLUSH, baseline copy with immutable recovery shadows, boot-record collection, inactive-slot staging/OFFER, selected-slot readback/ATTEMPT and reset candidates; '
                    + ('automatic exact native-ABI OS handoff; ' if standalone_candidate else 'no automatic OS entry; ')
                    + 'OS-derived HEALTHY is a separate native-storage OS role; no ACTIVE close or ordinary installation')
        configuration['instruction_cache_policy'] = 'owned-identity-mmu-dcache' if kind == 'os' or recovery_candidate else 'physical-cache-off'
        configuration['clock_policy'] = 'preserve-admitted-profile'
        configuration['unavailable'] = ['audio', 'durable-writes', 'clock-transitions',
                                        'cached-DMA', 'CDC-Link', 'Disk-Mode', 'standby',
                                        ('RTC-setting-physical-qualification' if rtc_write_candidate else 'RTC-setting')
                                        if kind == 'os' else 'RTC']
        if audio_candidate:
            configuration['unavailable'][0] = 'audio-physical-qualification'
        if link_candidate:
            configuration['unavailable'][4]='CDC transport'
        if native_storage_candidate:
            configuration['unavailable']=['clock-transitions','cached-DMA','CDC transport',
                                          'standby-physical-qualification']
            if not audio_candidate:
                configuration['unavailable'].append('audio')
            if not rtc_write_candidate:
                configuration['unavailable'].append('RTC-setting')
    if portable_serial:
        configuration['portable_serial'] = True
    if service_sources:
        configuration['link_optimization'] = dict(mode=link_optimization,
            sources=list(service_sources), compiler_flags=service_flags, linker_flags=lto_link_flags)
    if kind == "boot":
        configuration["boot_selector"] = boot_selector
        configuration["apple_firmware_fallback"] = not bringup
        configuration["startup_default_format"] = 1
    if kind == "os":
        configuration["system_config"] = str(system_config or "config/system.toml")
    # Keep generated inputs, objects, and final artifacts together for this
    # invocation. Build identities alone are insufficient: two builds with the
    # same identity can still overlap while one is writing its objects.
    dest = ROOT / "out" / ('bringup' if bringup else profile) / target / kind / "runs" / uuid.uuid4().hex
    dest.mkdir(parents=True, exist_ok=False)
    generated = dest / "generated"
    generated.mkdir(exist_ok=True)
    from .menu_definition import write_firmware_header
    write_firmware_header(generated)
    presentation = {}
    if spec.get("presentation_profile"):
        presentation = tomllib.loads((ROOT / "ui/profiles" / spec["presentation_profile"] / "profile.toml").read_text())
    target_header = [
        "#ifndef LINNET_TARGET_H",
        "#define LINNET_TARGET_H",
        f'#include "targets/{target}/hardware.h"',
        f'#define LINNET_TARGET_ID "{target}"',
        f'#define LINNET_TARGET_NAME "{spec["name"]}"',
        f'#define LINNET_NATIVE_STORAGE_USB_PID {spec.get("native_storage", {}).get("usb_pid", 0)}u',
        f'#define LINNET_NATIVE_STORAGE_INQUIRY "LINNET  {spec.get("native_storage", {}).get("friendly_name", "LINNET IPOD").removeprefix("LINNET ")[:16].ljust(16)}0001"',
        f'#define LINNET_BOARD_ID "{spec["board_id"]}"',
        f'#define LINNET_MODEL_ALIAS "{spec["model_alias"]}"',
        f'#define LINNET_SOC_ID "{spec["soc"]}"',
        f'#define LINNET_CPU_ID "{spec["cpu"]}"',
        f'#define LINNET_ARCHITECTURE_ID "{spec["architecture"]}"',
        f'#define LINNET_TARGET_NUMBER {spec["image_target"]}u',
        f'#define LINNET_LCD_WIDTH {spec["lcd_width"]}u',
        f'#define LINNET_LCD_HEIGHT {spec["lcd_height"]}u',
        f'#define LINNET_SOC_{spec["soc"].upper().replace("-","_")} 1',
        f'#define LINNET_LCD_FORMAT {LCD_FORMATS[spec["lcd_format"]]}u',
        f'#define LINNET_LCD_WIDTH_ASM {spec["lcd_width"]}',
        f'#define LINNET_LCD_HEIGHT_ASM {spec["lcd_height"]}',
        f'#define LINNET_ACTIVE_CLOCK_HZ {spec["active_clock_hz"]}u',
        f'#define LINNET_IDLE_CLOCK_HZ {spec["idle_clock_hz"]}u',
        f'#define LINNET_MUSIC_TITLES_ADDRESS {spec["resources"]["music_titles_address"]}',
        f'#define LINNET_MUSIC_TITLES_BYTES {spec["resources"]["music_titles_bytes"]}',
        f'#define LINNET_COVERFLOW_CATALOG_SLOTS {spec["resources"]["coverflow_catalog_slots"]}u',
        f'#define LINNET_RESIDENT_LIMIT_BYTES {spec["resident_limit_bytes"]}',
        f'#define LINNET_COVERFLOW_EXPANDED {int(spec.get("coverflow_cache") == "expanded")}u',
        f'#define LINNET_PHOTO_WIDTH {spec["media_photo_width"]}u',
        f'#define LINNET_PHOTO_HEIGHT {spec["media_photo_height"]}u',
        f'#define LINNET_VIDEO_WIDTH {spec["media_video_width"]}u',
        f'#define LINNET_VIDEO_HEIGHT {spec["media_video_height"]}u',
        f'#define LINNET_VIDEO_FPS {spec["media_video_fps"]}u',
        f'#define LINNET_ART_MAX_SIDE {spec["media_art_side"]}u',
        f'#define LINNET_VIDEO_CATALOG_PAGED {int(spec.get("video_catalog_cache") == "paged")}u',
        f'#define LINNET_VIDEO_PACKET_BYTES {spec.get("native_video", {}).get("sample_bytes", 65536)}u',
        f'#define LINNET_VIDEO_START_AUDIO_FRAMES {spec["video_start_audio_frames"]}u',
        f'#define LINNET_VIDEO_COLOR_GRAY4 {int(spec["media_video_color"] == "gray4")}u',
        f'#define LINNET_STORAGE_MAX_READ_SECTORS {spec["storage_max_read_sectors"]}u',
        f'#define LINNET_COP_DISPLAY {int(spec["cop_display"])}u',
        f'#define LINNET_COVERFLOW_SCANLINE {int(presentation.get("coverflow_renderer") == "scanline")}',
        f'#define LINNET_COP_DISPLAY_SOURCE "targets/{target}/cop-display.inc"',
        f'#define LINNET_SDRAM_BYTES {spec["sdram_bytes"]}',
        f'#define LINNET_LOAD_ADDRESS {spec["load_address"]}',
        f'#define LINNET_ENTRY_ADDRESS {spec["entry_address"]}',
        f'#define LINNET_OS_CAPACITY {spec["os_capacity_bytes"]}',
        f'#define LINNET_GAME_SLOT_OFFSET {slot_offset(spec)}',
        f'#define LINNET_GAME_SLOT_BYTES {GAME_SLOT_BYTES}',
        f'#define LINNET_STAGE_ADDRESS {spec["stage_address"]}',
        f'#define LINNET_STAGE_CAPACITY {spec["stage_bytes"]}',
        f'#define LINNET_LOADER_SNAPSHOT {spec["recovery_snapshot_address"]}',
        f'#define LINNET_LOADER_CAPACITY {spec["recovery_snapshot_bytes"]}',
        f'#define LINNET_MAILBOX_ADDRESS {spec["mailbox_address"]}',
        f'#define LINNET_MAILBOX_BYTES {spec["mailbox_bytes"]}',
        f'#define LINNET_FILE_WRAPPER_MODEL "{spec["installer"]["wrapper_model"]}"',
        f'#define LINNET_FILE_WRAPPER_CHECKSUM_SEED {spec["installer"]["wrapper_checksum_seed"]}u',
        f'#define LINNET_BOOT_APPLE_FALLBACK {int(not bringup)}',
        f'#define LINNET_BOOT_SELECTOR_ROCKBOX {int(kind == "boot" and not bringup)}',
        "#endif",
    ]
    target_header[-1:-1] = [f'#define {name} {value}' for name, value in presentation_defines(spec).items()]
    target_header[-1:-1] = [f'#define LINNET_{name.upper()} {int(spec.get("runtime_policy", {}).get(name, False))}'
                            for name in sorted(RUNTIME_POLICIES)]
    if bringup:
        target_header[-1:-1] = ['#define LINNET_N58_BRINGUP 1']
    (generated / "linnet_target.h").write_text("\n".join(target_header) + "\n")
    if spec['hal_family'] == 's5l8720':
        from tools.studio.nano4_policy import nand_policy
        nand_header, _ = nand_policy(ROOT / 'targets' / target / 'nand.toml')
        (generated / 'nand_policy.h').write_text(nand_header, encoding='ascii')
        if settings_binding is not None:
            lines = [f'#define LINNET_SETTINGS_PHYSICAL_BYTES {settings_binding["physical_bytes"]}u']
            for name in ('primary', 'apple'):
                value = settings_binding[name + '_block_sha256']
                lines.append(f'#define LINNET_SETTINGS_{name.upper()}_BLOCK_HASH ' +
                             '{' + ','.join('0x' + value[n:n+2] for n in range(0, 64, 2)) + '}')
            (generated / 'linnet_boot_settings.h').write_text('\n'.join(lines) + '\n', encoding='ascii')
        if root_binding is not None:
            lines=[]
            from tools.studio.nano4_initial_parameters import encode as encode_initial_parameters
            initial=root_binding.get('initial_os')
            parameters=encode_initial_parameters({**{name:root_binding[name] for name in
                ('current_bytes','current_sha256','desired_bytes','desired_sha256','apple_bytes','installation')},
                'initial_os':({name:initial[name] for name in ('bytes','sha256')} if initial else None)})
            lines.append('#define LINNET_ROOT_PARAMETERS {'+','.join(str(n) for n in parameters)+'}')
            for name in ('current_sha256','desired_sha256','installation'):
                lines.append('#define LINNET_ROOT_'+name.upper()+' {'+','.join(str(n) for n in bytes.fromhex(root_binding[name]))+'}')
            for name in ('current_bytes','desired_bytes','apple_bytes'):
                lines.append('#define LINNET_ROOT_'+name.upper()+' '+str(root_binding[name])+'u')
            if root_binding.get('initial_os') is not None:
                initial=root_binding['initial_os']
                lines.append('#define LINNET_ROOT_INITIAL_OS_BYTES '+str(initial['bytes'])+'u')
                lines.append('#define LINNET_ROOT_INITIAL_OS_SHA256 {'+','.join(str(n) for n in bytes.fromhex(initial['sha256']))+'}')
            (generated/'linnet_root_prepare.h').write_text('\n'.join(lines)+'\n',encoding='ascii')
    ui_report = None
    if kind == "os":
        from tools.content.compiler import compile_system
        ui_report = compile_system(ROOT, generated, Path(system_config) if system_config else None,
                                   target_override=target)
        # The compiler identity covers the exact selected input bytes, including
        # configuration/assets under excluded output or cache directories.
        configuration["content_id"] = ui_report["content_id"]
    version = tomllib.loads((ROOT / (system_config or "config/system.toml")).read_text(encoding="utf-8"))["system"]["version"]
    if not isinstance(version, str) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,23}", version):
        raise ValueError("system version is not safe for the firmware About screen")
    configuration['version'] = version
    source_inventory = []
    build_id = source_identity(configuration, chain, source_inventory)
    (generated / "linnet_build.h").write_text('#define LINNET_BUILD_ID "' + build_id + '"\n#define LINNET_BUILD_ID_BYTES {' + ','.join('0x' + build_id[i:i+2] for i in range(0, 64, 2)) + '}\n#define LINNET_SYSTEM_VERSION "' + version + '"\n')
    with (generated / "linnet_build.h").open('a') as header:
        header.write('#define LINNET_USB_SERIAL "' + device_serial + '"\n')
        if closed_gc_fallback_sha is not None:
            header.write('#define LINNET_N58_CLOSED_GC_FALLBACK_SHA256_BYTES {' +
                ','.join('0x'+closed_gc_fallback_sha[n:n+2] for n in range(0,64,2)) + '}\n')
        if portable_serial:
            header.write('extern const char ln_bundle_serial[33];\n'
                '#undef LINNET_USB_SERIAL\n#define LINNET_USB_SERIAL ln_bundle_serial\n')
    if portable_serial:
        (generated / 'bundle_serial.c').write_text('const char ln_bundle_serial[33] = "' + device_serial + '";\n')
    prefix = f"linnet-{kind}-{version}-{target}-{profile}-{build_id[:12]}"
    if bringup:
        prefix = f"linnet-bringup-{kind}-{version}-{target}-{build_id[:12]}"
    target_sources = spec["sources"]
    if bringup:
        from tools.studio.targets import conventional_sources
        target_sources = {role: str(path.relative_to(ROOT)) for role, path in
                          conventional_sources(ROOT / 'targets' / target, spec).items()}
    hal = ROOT / "hal" / spec["hal_family"]
    # A target may trade Boot speed for size when it shares a fixed NOR slot.
    optimization = "-Oz" if spec["boot_size_optimization"] and kind == "boot" else "-Os"
    # Each backend keeps its include paths, optimization, and warning exceptions
    # beside its selected sources below. ARM4 codec tuning also applies to the
    # ARM926 build; native video decoding has its own target-independent rule.
    backend_flags = {
        'aac': ['-Ithird_party/aac','-Ithird_party/aac/faad','-Ithird_party/aac/lib',
                '-O3','-fomit-frame-pointer','-DCPU_ARM=1','-DARM_ARCH=4'],
        # libmad requantization and synthesis need O3 on the ARM7 playback path.
        'mp3': ['-Ithird_party/libmad','-O3','-fomit-frame-pointer','-DCPU_ARM_CLASSIC=1'],
        'vorbis': ['-Ithird_party/vorbis','-Ithird_party/aac/lib'],
        'h264bsd': ['-O3','-fomit-frame-pointer','-Wno-unused-parameter',
                    '-Wno-unused-but-set-variable','-include','services/video/native/compat.h'],
        'pvmp4': ['-O3','-fomit-frame-pointer','-fno-exceptions','-fno-rtti',
                  '-DDEC_NOPOSTPROC','-Ithird_party/pvmp4/compat','-Ithird_party/pvmp4',
                  '-Wno-unused-parameter','-Wno-unused-but-set-variable','-Wno-sign-compare'],
        'native_video': ['-O3','-fomit-frame-pointer'],
    }
    sources, source_origins, source_flags = [], [], []
    def add_sources(paths, origin, extra_flags=()):
        if not paths:
            raise ValueError(f"no build sources selected for {origin}")
        sources.extend(paths)
        source_origins.extend([origin] * len(paths))
        source_flags.extend([list(extra_flags) +
                            (service_flags if path.relative_to(ROOT).as_posix() in service_sources else [])
                            for path in paths])
    if quarantine_record is not None:
        from tools.studio.nano4_initial_quarantine import source as quarantine_source
        candidate_source = generated/'initial_quarantine_policy.c'
        candidate_source.write_text(quarantine_source(quarantine_record), encoding='ascii')
        add_sources([candidate_source], 'immutable initial quarantine candidate')
    add_sources([ROOT / target_sources["startup"], hal / "entry.S",
                 ROOT / target_sources["platform"], ROOT / target_sources["lcd"],
                 ROOT / "kernel/main.c", ROOT / "kernel/memory.S"], "base startup")
    if portable_serial:
        add_sources([generated / 'bundle_serial.c'], 'portable USB serial', ['-fno-lto'])
    add_sources([ROOT / "boot/src/linnet_boot.c"], "boot service")
    if link_candidate or recovery_link_candidate:
        add_sources([ROOT/'hal/link/link.c',ROOT/'hal/link/dispatch.c',
                     ROOT/'boot/src/loader.c',hal/'link.c'], 'native Linnet Link')
        if not recovery_link_candidate:
            add_sources([ROOT/'kernel/platform_link.c'], 'native OS Link controls')
    if profile!='release' or link_candidate:
        add_sources([ROOT/'kernel/storage_link_readonly.c'],'Link storage observations')
    if bringup and not audio_candidate:
        # The existing owned EABI helpers also serve the UI when audio's
        # ordinary source selection (which supplies them) is not linked.
        add_sources([ROOT / 'services/audio/vorbis/division.c'], 'ARM EABI runtime')
    add_sources([hal / name for name in ("core.c", "input.c")], "HAL core")
    add_sources([ROOT / target_sources["power"]], "target power")
    for directory in (hal, ROOT / "targets" / target):
        source_list = directory / "SOURCES"
        if source_list.is_file():
            for line_number, name in enumerate(source_list.read_text().splitlines(), 1):
                source = (ROOT / name).resolve()
                if not name:
                    raise ValueError(f"Invalid platform source in {source_list}: {name}")
                if not source.is_relative_to(ROOT) or not source.is_file():
                    raise ValueError(f"Invalid platform source in {source_list}: {name}")
                add_sources([source], f"{source_list.relative_to(ROOT).as_posix()}:{line_number}")
    add_sources([ROOT / target_sources["display"], ROOT / target_sources["device"]], "target display and device")
    if not bringup:
        add_sources([ROOT / target_sources["codec"]], "target codec")
    if "display_assembly" in target_sources:
        add_sources([ROOT / target_sources["display_assembly"]], "target display assembly")
    if kind == "os" and "coprocessor" in target_sources:
        add_sources([ROOT / target_sources["coprocessor"]], "target coprocessor")
    if kind == "os" and spec.get("cop_display", False):
        add_sources([ROOT / "targets" / target / name for name in ("video_blit.c", "video_blit.S")], "COP display")
    if kind == "os":
        add_sources([ROOT / name for name in
                     ("kernel/executive.c", "kernel/runtime.c", "kernel/wheel_motion.c")], "OS runtime")
        add_sources([ROOT / "ui/runtime/shell_adapter.c", ROOT / "services/display/clock.c", ROOT / "services/display/preferences.c"], "OS display")
    if profile != "release" and not native_developer:
        if not link_candidate:
            add_sources(sorted((ROOT / "hal/link").glob("*.c")), "development link")
            add_sources([ROOT / "boot/src/loader.c"], "development loader")
        add_sources([ROOT / "boot/src/sha256.c"], "development integrity", ['-O2'])
        if not bringup:
            add_sources([hal / name for name in ("usb.c", "recovery.c")], "development HAL")
        if (hal / "recovery.S").is_file():
            add_sources([hal / "recovery.S"], "development recovery")
        add_sources([ROOT / "kernel/development.c"], "development kernel")
        if kind == "os" and not link_candidate:
            add_sources([ROOT / "kernel/platform_link.c"], "development OS")
    if spec["hal_family"] == "pp502x" and (profile != "release" or kind == "os"):
        add_sources([hal / "disk_mode.c"], "PP502x disk mode")
        if profile == "release":
            add_sources([hal / "usb.c"], "PP502x release USB")
    if spec["hal_family"] == "s5l8702" and profile == "release":
        add_sources([hal / "usb.c"], "Classic release Disk Mode USB")
    # -Oz emits an unavailable __aeabi_idiv helper for block's pointer-distance
    # division, so this translation unit keeps -Os in a size-tuned Boot.
    add_sources([ROOT / "services/storage/block.c"], "storage block",
                ['-Os'] if optimization == '-Oz' else ())
    if target == 'video5g-m25' and kind == 'os':
        add_sources([ROOT / 'services/storage/resident.c'], 'resident native media', ['-O2'])
    add_sources([ROOT / name for name in (
        "services/storage/fat32.c",
        "services/storage/storage.c", "services/state/store.c",
        "services/update/update.c")], "storage and state")
    add_sources([hal / "persistent_enter.S"], "HAL persistence")
    add_sources([hal / ("native_ata.c" if native_storage_candidate else "ata.c")], "HAL storage block adapter")
    if native_storage_candidate:
        add_sources([hal / "native_sha256.c", hal / "native_sha256_arm.S"], "native Nano integrity", ['-O2'])
    elif profile == "release":
        add_sources([ROOT / "boot/src/sha256.c"], "release integrity", ['-O2'])
    else:
        add_sources([ROOT / "kernel/storage_link.c"], "development storage")
    if kind == "os":
        add_sources([ROOT/"ui/runtime/ui.c"], "OS UI runtime")
        add_sources([generated/"linnet_ui.c"], "generated OS UI",
                    ('-O2',) if ui_report['features'].get('cover_flow', False) else ())
        add_sources([ROOT/"services/display/settings.c"], "OS display settings")
        if ui_report.get('native_linked'):
            add_sources([ROOT/name for name in ui_report['native_linked']], 'linked native canvas services')
        if 'services/games/manager.c' in ui_report.get('native_linked',[]):
            add_sources([ROOT/'services/games/package.c',ROOT/'services/games/saves.c'], 'native game format and saves')
    compiler_target = "arm-none-eabi" if spec["endianness"] == "little" else "armeb-none-eabi"
    flags = [f"--target={compiler_target}", f'-mcpu={spec["cpu"]}', f'-march={spec["architecture"]}', "-marm", "-mfloat-abi=soft", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-ffunction-sections", "-fdata-sections", optimization, "-Wall", "-Wextra", "-Werror", "-I.", "-Iboot/include", f"-DLINNET_PROFILE_{profile.upper()}=1", f"-DLINNET_IMAGE_{kind.upper()}=1", f'-D{spec["target_define"]}=1']
    flags += ["-I" + str(generated), f"-DLINNET_PROBE_CRASH={int(probe == 'crash')}", f"-DLINNET_PROBE_HANG={int(probe == 'hang')}"]
    if maintenance_candidate:
        flags += ['-DLINNET_N58_RAM_MAINTENANCE=1']
        if maintenance_cold_cache:flags += ['-DLINNET_N58_RAM_COLD_R_CACHE=1']
        if retirement:
            flags += ['-DLINNET_N58_RAM_QUARANTINE=1',
                '-DLINNET_N58_QUARANTINE_ROOT_SHA={'+','.join(str(n) for n in bytes.fromhex(maintenance_retire_root))+'}']
    flags += ["-DLINNET_PLATFORM_CORE=1", "-DLINNET_STORAGE=1"]
    if link_candidate or recovery_link_candidate:
        flags += ['-DLINNET_N58_LINK_CANDIDATE=1']
    if recovery_link_candidate:
        flags += ['-DLINNET_N58_RECOVERY_LINK_CANDIDATE=1']
    if closed_gc_candidate:
        flags += ['-DLINNET_N58_CLOSED_GC_CANDIDATE=1']
        if recovery_pair_role == 'paired':
            flags += ['-DLINNET_N58_CLOSED_GC_PAIRED=1']
    if native_storage_candidate:
        flags += ['-DLINNET_N58_NATIVE_STORAGE_CANDIDATE=1','-DLINNET_N58_RECOVERY_CANDIDATE=1',
                  '-DLINNET_N58_RECOVERY_WRITE_CANDIDATE=1','-DLINNET_N58_FREE_AUDIT_CANDIDATE=1',
                  '-DLINNET_N58_RAW_SOURCE_CANDIDATE=1','-DLINNET_N58_WAL_BASELINE_CANDIDATE=1',
                  '-DLINNET_N58_NAND_WRITE_CANDIDATE=1','-DLINNET_N58_NATIVE_IMAGE_READER=1',
                  '-DLINNET_N58_CLOSED_REPAIR_CANDIDATE=1','-DLINNET_N58_BOOT_AREA_AUDIT_CANDIDATE=1']
    if standalone_candidate:
        flags += ['-DLINNET_N58_STANDALONE_CANDIDATE=1']
    if spec['hal_family'] == 's5l8720':
        # SDRAM-native code may observe MIU admission, never retrain or probe
        # over itself. Preserve the original mapper's qualified BCH path.
        flags += ['-DLINNET_N58_SDRAM_RUNTIME', '-DLINNET_N58_BCH_FAST']
        if device_vfl:flags += ['-DLINNET_N58_DEVICE_VFL=1']
        if initial_verified_remap_candidate:flags += ['-DLINNET_N58_INITIAL_VERIFIED_REMAP_CANDIDATE=1']
        if initial_relocation_plan_candidate:flags += ['-DLINNET_N58_INITIAL_RELOCATION_PLAN_CANDIDATE=1']
        if initial_commission_candidate:
            flags += ['-DLINNET_N58_INITIAL_COMMISSION_CANDIDATE=1','-DLINNET_N58_RAW_SOURCE_CANDIDATE=1',
                      '-DLINNET_N58_NAND_WRITE_CANDIDATE=1']
        if kind == 'os' or recovery_candidate:
            flags += ['-DLINNET_N58_NATIVE_MMU=1']
            if rtc_write_candidate:flags += ['-DLINNET_N58_RTC_WRITE_CANDIDATE=1']
            if clock_measure_candidate:flags += ['-DLINNET_N58_CLOCK_MEASURE_CANDIDATE=1']
            if free_audit_candidate:flags += ['-DLINNET_N58_FREE_AUDIT_CANDIDATE=1']
        if recovery_candidate:
            flags += ['-DLINNET_N58_RECOVERY_CANDIDATE=1','-DLINNET_N58_FREE_AUDIT_CANDIDATE=1',
                      '-DLINNET_N58_RAW_SOURCE_CANDIDATE=1','-DLINNET_N58_WAL_BASELINE_CANDIDATE=1',
                      '-DLINNET_N58_INITIAL_REPLAY_CANDIDATE=1']
            if recovery_write_candidate:
                flags += ['-DLINNET_N58_RECOVERY_WRITE_CANDIDATE=1','-DLINNET_N58_NAND_WRITE_CANDIDATE=1',
                          '-DLINNET_N58_NATIVE_IMAGE_READER=1','-DLINNET_N58_CLOSED_REPAIR_CANDIDATE=1',
                          '-DLINNET_N58_BOOT_AREA_AUDIT_CANDIDATE=1']
        if bringup:
            flags += ['-DLINNET_N58_FTL_AUDIT=1']
        if settings_binding is not None:
            flags += ['-DLINNET_N58_BOOT_SETTINGS_CANDIDATE=1']
            if boot_settings_program_candidate:
                flags += ['-DLINNET_N58_BOOT_SETTINGS_PROGRAM_CANDIDATE=1']
            if boot_settings_interrupt_candidate:
                flags += ['-DLINNET_N58_BOOT_SETTINGS_INTERRUPTION_CANDIDATE=1']
        if root_binding is not None:
            flags += ['-DLINNET_N58_ROOT_PREPARE_CANDIDATE=1','-DLINNET_N58_BOOT_AREA_AUDIT_CANDIDATE=1']
            if root_binding.get('initial_os') is not None:flags += ['-DLINNET_N58_INITIAL_OS_CANDIDATE=1']
            if root_program_candidate:flags += ['-DLINNET_N58_ROOT_PROGRAM_CANDIDATE=1']
    if kind == "os":
        flags += ["-DLINNET_NATIVE_UI=1"]
    if kind == "os" and (not bringup or audio_candidate):
        flags += ["-DLINNET_AUDIO=1"]
        add_sources([hal/'audio.c',ROOT/'services/audio/codec_pcm.c'], "OS audio")
        if audio_candidate:
            flags += ['-DLINNET_N58_AUDIO_CANDIDATE=1']
            add_sources([hal/'pcm_dma.c'], 'N58 audio DMA owner')
        add_sources([ROOT/'services/music/player.c',ROOT/'services/music/database.c'], "music playback")
        add_sources([ROOT/'services/music/library.c',ROOT/'services/music/controller.c',ROOT/'services/music/queue.c',ROOT/'services/music/ui.c'], "music library")
        add_sources([ROOT/'services/music/artwork.c'], "music artwork")
        add_sources([ROOT/'services/music/browser.c'], "music browser")
        add_sources([ROOT/'services/music/search.c',ROOT/'services/music/profile.c',ROOT/'services/music/settings.c'], "music settings")
        add_sources([ROOT/'services/music/queue_view.c',ROOT/'services/music/collections.c'], "music views")
        add_sources([ROOT/'services/music/decoder.c'], "music decoder")
        add_sources([ROOT/'services/audio/dsp.c'], "audio DSP", ['-O2'])
        add_sources([ROOT/'services/audio/dsp_arm.S'], "audio DSP assembly")
        add_sources([ROOT/'services/audio/mp3/mp3.c',ROOT/'services/audio/mp3/bits.c',ROOT/'services/audio/mp3/framing.c'], "MP3 service", backend_flags['mp3'])
        add_sources([ROOT/'services/music/history.c'], "music history")
        add_sources([ROOT/'services/music/history_pages.c',ROOT/'services/music/journal_pages.c'], "music history pages")
        add_sources([ROOT/'services/audio/flac/flac.c'], "FLAC service")
        add_sources([ROOT/'services/audio/flac/framing.c'], "FLAC framing", ['-O3'])
        add_sources([ROOT/'services/audio/flac/lpc.c',ROOT/'services/audio/flac/fixed.c',ROOT/'services/audio/flac/output.c',ROOT/'services/audio/alac/output.c'], "lossless PCM output", ['-O3'])
        add_sources([ROOT/'third_party/flac/decoder.c'], "FLAC backend")
        add_sources([ROOT/'services/audio/m4a/demux.c'], "M4A container")
        add_sources([ROOT/'services/audio/alac/alac.c'], "ALAC service")
        add_sources([ROOT/'services/audio/alac/predict_four.c'], "ALAC four-tap prediction")
        add_sources([ROOT/'services/audio/alac/predict.c'], "ALAC prediction", ['-O3'])
        add_sources([ROOT/'third_party/alac/alac.c'], "ALAC backend")
        add_sources([ROOT/'services/audio/aac/aac.c',ROOT/'services/audio/aac/bits.c',ROOT/'services/audio/aac/stereo.c',ROOT/'services/audio/aac/reconstruct.c',ROOT/'services/audio/aac/tns.c',ROOT/'services/audio/aac/gain.c'], "AAC service", backend_flags['aac'])
        add_sources([ROOT/'services/audio/aac/window_arm.S'], "AAC window arithmetic")
        add_sources([ROOT/'services/audio/aac/m4a.c'], "AAC M4A container")
        aac_sources = [ROOT/'third_party/aac'/name for name in (ROOT/'third_party/aac/SOURCES').read_text().splitlines() if name]
        add_sources([source for source in aac_sources if source.parent.name != 'lib'],
                    "third_party/aac/SOURCES (FAAD)", backend_flags['aac'])
        # Shared transforms remain vendored with their provenance and retain
        # the same ARM tuning. Link once for both AAC and Tremor; they are not
        # Linnet runtime code or a second copy of either decoder.
        add_sources([source for source in aac_sources if source.parent.name == 'lib'],
                    "third_party/aac/SOURCES (shared AAC/Vorbis FFT/MDCT)", backend_flags['aac'])
        add_sources([ROOT/'services/audio/vorbis'/name for name in ('vorbis.c','pool.c','division.c','bits.c')], "Vorbis service", backend_flags['vorbis'])
        add_sources([ROOT/'services/audio/vorbis'/name for name in ('reconstruct.c','overlap.c')], "Vorbis reconstruction", ['-O3','-Ithird_party/vorbis'])
        add_sources([ROOT/'third_party/vorbis'/name for name in ('block.c','codebook.c','floor0.c','floor1.c','info.c','mapping0.c','registry.c','res012.c','sharedbook.c','synthesis.c','window.c')], "Vorbis backend", backend_flags['vorbis'])
        add_sources([ROOT/'services/audio/vorbis/coupling.c'], "Vorbis channel reconstruction", ['-O3'])
        add_sources([ROOT/'services/audio/mp3/reorder.c',ROOT/'services/audio/mp3/overlap.S'], "MP3 spectral order", ['-O3'])
        add_sources([ROOT/'third_party/libmad'/name for name in ('huffman.c','layer3.c','synth.c','imdct_l_arm.S','synth_full_arm.S')], "MP3 backend", backend_flags['mp3'])
        flags += ['-fwrapv']
        if profile!='release' or link_candidate:
            add_sources([ROOT/'kernel/audio_link.c'], "development audio")
    if kind == 'os' and ui_report['features'].get('cover_flow', False):
        flags += ['-DLINNET_COVERFLOW=1']
        if target == 'video5g-m25':
            flags += ['-DLINNET_COVERFLOW_PACKED=1']
            add_sources([ROOT/'services/video/ipvf/lz4_arm.S'], 'packed artwork LZ4 decoder')
            add_sources([ROOT/'services/video/ipvf/lz4.c'], 'packed artwork LZ4 copy', ['-O2'])
    if kind == 'os' and ui_report['features'].get('video', True):
        flags += ['-DLINNET_VIDEO=1']
        video_backend = spec['media_video_backend']
        add_sources([ROOT/'services/video/catalog.c'], "video catalog")
        player_flags = (backend_flags['native_video'] if video_backend == 'native-mp4' else
                        ['-O2'] if video_backend == 'ipvf' else ())
        add_sources([ROOT/target_sources['video']], "target video player", player_flags)
        if video_backend == 'ipvf':
            add_sources(sorted((ROOT/'services/video/ipvf').glob('*.S')), "IPVF assembly")
            add_sources([ROOT/'services/video/ipvf/lz4.c'], 'IPVF LZ4 copy', ['-O2'])
        if video_backend in ('native-mp4', 'bcm-mp4'):
            flags += ['-DLINNET_VIDEO_MP4=1']
            add_sources([ROOT/'services/video/mp4.c'], "MP4 service")
        if video_backend == 'native-mp4':
            flags += [f"-DLINNET_H264_MAX_WIDTH={spec['native_video']['h264_width']}",
                      f"-DLINNET_H264_MAX_HEIGHT={spec['native_video']['h264_height']}"]
            add_sources([ROOT/'services/video/native/decoder.c',ROOT/'services/video/native/yuv.c'],
                        "native video decoder", backend_flags['native_video'])
            add_sources(sorted((ROOT/'third_party/h264bsd').glob('*.c')), "H.264 backend", backend_flags['h264bsd'])
            if spec['cpu'] == 'arm926ej-s':
                flags += ['-DLINNET_ARM926_YUV=1']
                add_sources([ROOT/'hal/arm926/yuv.S'], "ARM926 YUV")
            if spec['mpeg4_decoder'] in ('pvmp4','s5l8702-vpu'):
                flags += ['-DLINNET_MPEG4=1']
                add_sources([ROOT/'services/video/native/mpeg4_memory.c'],
                            "MPEG-4 memory", backend_flags['native_video'])
                add_sources([ROOT/('hal/s5l8702/mpeg4.cpp' if spec['mpeg4_decoder'] == 's5l8702-vpu' else 'services/video/native/mpeg4.cpp')],
                            "MPEG-4 decoder", backend_flags['pvmp4'])
                if spec['mpeg4_decoder'] == 's5l8702-vpu':
                    flags += ['-DLINNET_MPEG4_VPU=1']
                    add_sources([ROOT/'hal/s5l8702/mpeg4_vpu.c'], "S5L8702 MPEG-4 VPU")
                add_sources([ROOT/'third_party/pvmp4'/name for name in (ROOT/'third_party/pvmp4/SOURCES').read_text().splitlines() if name],
                            "third_party/pvmp4/SOURCES", backend_flags['pvmp4'])
            decoder = spec['h264_decoder']
            if decoder == 's5l8702-vpu' and spec['soc'] == 's5l8702':
                flags += ['-DLINNET_H264_VPU=1']
                add_sources([ROOT/'hal/s5l8702/h264.c'], "S5L8702 H.264 decoder", backend_flags['native_video'])
                add_sources([ROOT/'hal/s5l8702/vpu.c'], "S5L8702 VPU")
            elif decoder == 'software':
                add_sources([ROOT/'services/video/native/h264.c'], "software H.264 decoder", backend_flags['native_video'])
            else:
                raise ValueError(f'Unsupported H.264 decoder: {decoder}')
    if kind == 'os':
        flags += ['-DLINNET_BATTERY_GUARD=1']
        if profile!='release':flags += ['-DLINNET_AUDIO_CACHE_DIAGNOSTIC=1']
        add_sources([ROOT/'services/power/battery.c'], "OS battery")
    if kind == 'os':
        flags += ['-DLINNET_NOTES=1']
        add_sources(sorted((ROOT/'services/notes').glob('*.c')), "Notes service")
    if kind == 'os' and ui_report['features'].get('files', False):
        flags += ['-DLINNET_FILES=1']
        add_sources(sorted((ROOT/'services/files').glob('*.c')), 'Files service')
    if kind == 'os' and ui_report['features'].get('photos', True):
        flags += ['-DLINNET_PHOTOS=1']
        add_sources(sorted((ROOT/'services/photos').glob('*.c')), "Photos service")
    seen_sources = {}
    source_selections = []
    for source, origin, extra_flags in zip(sources, source_origins, source_flags):
        if not source.is_relative_to(ROOT) or not source.is_file():
            raise ValueError(f"missing or external build source {source} selected by {origin}")
        resolved = source.resolve()
        if not resolved.is_relative_to(ROOT):
            raise ValueError(f"external build source {source} selected by {origin}")
        if resolved in seen_sources:
            raise ValueError(f"duplicate build source {source.relative_to(ROOT)} selected by "
                             f"{seen_sources[resolved]} and {origin}")
        seen_sources[resolved] = origin
        source_selections.append(dict(path=source.relative_to(ROOT).as_posix(),
                                      origin=origin, compiler_flags=extra_flags))
    objects = []
    compile_commands = []
    object_names = Counter(source.relative_to(ROOT).as_posix().replace('/', '_') + '.o'
                           for source in sources)
    for source, codec_flags in zip(sources, source_flags):
        source_path = source.relative_to(ROOT)
        flat_name = source_path.as_posix().replace('/', '_') + '.o'
        obj = (dest / flat_name if object_names[flat_name] == 1 else
               dest / 'objects' / source_path.with_suffix(source_path.suffix + '.o'))
        obj.parent.mkdir(parents=True, exist_ok=True)
        language = (["-std=gnu17"] if source.suffix == ".c" else
                    ["-std=gnu++17", "-nostdinc++"] if source.suffix == ".cpp" else [])
        compile_commands.append([chain['compiler']['path'], *flags, *codec_flags, *language,
                                 "-c", source, "-o", obj])
        objects.append(obj)
    # Header generation and source selection have finished. Compile only the
    # independent translation units here; the linker retains source order.
    use_object_cache = os.environ.get('LINNET_OBJECT_CACHE', '1') != '0'
    cache_hits = 0
    if use_object_cache:
        from .object_cache import compile_object, include_names
        object_cache_root = ROOT / 'out' / 'object-cache-v1'
        name_inventory = include_names(ROOT, generated, chain['compiler']['path'],
                                       source_inventory, run)

        def compile_one(command):
            return compile_object(command, ROOT, generated, chain['compiler']['sha256'],
                                  name_inventory, object_cache_root, run)
    else:
        def compile_one(command):
            run(command)
            return False
    if jobs == 1:
        for command in compile_commands:
            cache_hits += compile_one(command)
    else:
        with ThreadPoolExecutor(max_workers=jobs) as executor:
            futures = [executor.submit(compile_one, command) for command in compile_commands]
            try:
                for future in as_completed(futures):
                    cache_hits += future.result()
            except Exception:
                for future in futures:
                    future.cancel()
                raise
    elf = dest / (prefix + ".elf")
    mapfile = dest / (prefix + ".map")
    script = generated / "memory.ld"
    memory_flags = ["-DLINNET_PLATFORM_CORE=1", "-DLINNET_STORAGE=1"]
    if native_storage_candidate and kind == 'os':
        memory_flags.append("-DLINNET_N58_NATIVE_STORAGE_CANDIDATE=1")
    if kind == 'os':
        if not bringup or audio_candidate:memory_flags += ['-DLINNET_AUDIO=1']
        if ui_report['features'].get('cover_flow',False):memory_flags += ['-DLINNET_COVERFLOW=1']
    run([chain['compiler']['path'], "-E", "-P", "-x", "c", "-I" + str(ROOT), "-I" + str(generated), f"-DLINNET_PROFILE_{profile.upper()}=1", f"-DLINNET_IMAGE_{kind.upper()}=1", *memory_flags, ROOT / target_sources["linker"], "-o", script])
    response = generated / "objects.rsp"
    response.write_text("\n".join('"' + path.as_posix() + '"' for path in objects) + "\n", encoding="utf-8")
    run([chain['linker']['path'], '-m', 'armelf', "-T", script, "--gc-sections", *lto_link_flags,
         "-Map=" + str(mapfile), "-o", elf, "@" + str(response)])
    raw = dest / (prefix + ".bin")
    run([chain['objcopy']['path'], "-O", "binary", elf, raw])
    symbols = run([chain['nm']['path'], "-S", "--size-sort", elf])
    sections = []
    raw_elf = elf.read_bytes()
    byte_order = "<" if spec["endianness"] == "little" else ">"
    section_offset = struct.unpack_from(byte_order + "I", raw_elf, 32)[0]
    section_size, section_count, string_index = struct.unpack_from(byte_order + "HHH", raw_elf, 46)
    section_headers = [struct.unpack_from(byte_order + "10I", raw_elf, section_offset + i * section_size) for i in range(section_count)]
    strings_header = section_headers[string_index]
    strings = raw_elf[strings_header[4]:strings_header[4] + strings_header[5]]
    for section in section_headers:
        if section[2] & 2:
            name = strings[section[0]:].split(b'\0', 1)[0].decode()
            sections.append(dict(name=name, address=section[3], bytes=section[5], stored=section[1] != 8))
    (dest / (prefix + ".symbols")).write_text(symbols + "\n")
    payload = raw.read_bytes()
    if recovery_update_wire is not None:
        bss = next(item for item in sections if item['name'] == '.bss')
        extent = len(payload) + len(recovery_update_wire)
        if extent + 128 > spec['os_capacity_bytes'] or extent > bss['address'] + bss['bytes'] - spec['load_address']:
            raise ValueError('Paired Nano Recovery exceeds the safe startup image extent')
    # Recovery occupies the on-flash slot after the linked OS extent.
    # The Nano hashes the complete image before it initializes resident BSS.
    envelope = pack(payload + (recovery_update_wire or b''), profile, build_id,
                    spec["load_address"], spec["entry_address"], target)
    if device_vfl or initial_verified_remap_candidate:
        if admission_mode(envelope,paired=recovery_update_wire is not None)!=selected_mode:
            raise ValueError('Nano executable does not contain the selected NAND admission mode')
    artifacts = dict(elf=elf, raw=raw, map=mapfile)
    if not bringup or link_candidate:
        los = dest / (prefix + ".los")
        los.write_bytes(envelope)
        artifacts['los'] = los
    if not bringup:
        ipod = dest / (prefix + ".ipod")
        install = spec["installer"]
        model_code = install["wrapper_model"].encode("ascii")
        ipod.write_bytes(struct.pack(">I4s", (install["wrapper_checksum_seed"] + sum(payload)) & 0xffffffff, model_code) + payload)
        artifacts.update(los=los, ipod=ipod)
    verification = verify_release(envelope, symbols + mapfile.read_text()) if profile == "release" and not bringup else None
    watchdog_limitation = None if spec["hal_family"] == "s5l8702" else (
        "FIQ watchdog depends on FIQ delivery; COP reset escalation requires a live COP monitor."
        if "coprocessor" in target_sources else "Watchdog recovery requires FIQ delivery.")
    resident_limit = 1048576
    if kind == 'os':
        resident_limit = spec['resident_limit_bytes']
        if spec['hal_family'] == 'pp502x' and not ui_report['features'].get('cover_flow', False):
            resident_limit = 5505024
    image = inspect(envelope) if not bringup else dict(format='native-bringup-raw', target_id=target,
        profile=profile,build_id=build_id,payload_bytes=len(payload),load_address=spec['load_address'],
        entry_address=spec['entry_address'],sha256=hashlib.sha256(payload).hexdigest())
    report = dict(**configuration, build_id=build_id, toolchain=chain, image=image,
                  object_cache=dict(enabled=use_object_cache, hits=cache_hits,
                                    misses=len(compile_commands)-cache_hits),
                  source_files=[selection['path'] for selection in source_selections],
                  source_selections=source_selections,
                  artifacts={key: str(path.relative_to(ROOT)) for key, path in artifacts.items()},
                  memory=dict(regions=sections, total_allocated_bytes=sum(s['bytes'] for s in sections), resident_limit_bytes=resident_limit, retained_limit_bytes=spec['mailbox_bytes'],
                              static_budget=memory_budget(sections, spec, resident_limit)),
                  release_exclusion=verification, limitation=watchdog_limitation)
    report['version'] = version
    if link_candidate:
        report['native_link_image_sha256'] = hashlib.sha256(envelope).hexdigest()
    if portable_serial:
        from tools.studio.firmware_binding import describe_binding
        report['serial_binding'] = describe_binding(envelope, symbols, device_serial)
    if ui_report is not None:report["ui"]=ui_report
    (dest / (prefix + ".json")).write_text(json.dumps(report, indent=2) + "\n")
    if use_object_cache:
        from .object_cache import trim
        trim(object_cache_root)
    return report
