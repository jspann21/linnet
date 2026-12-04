"""Package the Windows Media Manager with its Python runtime and dependencies."""
import os
import hashlib
import re
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import tomllib
import zipfile

from tools.studio.targets import ROOT
from tools.studio.media_identity import APP_USER_MODEL_ID, ICON_PATH


def _publish(source, output):
    """Stage beside the destination so publication works across volumes."""
    with tempfile.TemporaryDirectory(prefix='.linnet-package-', dir=output.parent) as temporary:
        staged = Path(temporary) / output.name
        shutil.copyfile(source, staged)
        with source.open('rb') as original, staged.open('rb') as copied:
            if hashlib.file_digest(original, 'sha256').digest() != hashlib.file_digest(copied, 'sha256').digest():
                raise OSError('Package copy failed verification.')
        # Windows rename refuses to replace an output created by another build.
        staged.rename(output)


def _stage_nano_update(work, release_dir, explicit, include_update, *, profile='release'):
    """Validate the selected release input before adding it to either Windows package."""
    if not include_update:
        if explicit is not None:
            raise ValueError('Choose either an explicit Nano update or a build without the update.')
        return None
    from tools.studio import nano4_native_update
    if explicit is None and profile == 'dev':
        return None
    source = Path(explicit) if explicit is not None else release_dir / 'linnet-nano4g-player-update.zip'
    if explicit is None and not source.exists():
        return None
    package, _ = nano4_native_update.load(source)
    manifest = package['manifest']
    if package['profile'] != profile:
        raise ValueError('Select a Nano update ZIP for the requested firmware profile.')
    if explicit is None and (manifest['development_only'] or not manifest['hardware_qualified']):
        raise ValueError('The local Nano update is a development build. Select it explicitly with '
                         '--nano-update for a maintainer package, or use --without-nano-update.')
    resource = (nano4_native_update.BUNDLED_DEVELOPER_UPDATE if profile == 'dev'
                else nano4_native_update.BUNDLED_UPDATE)
    destination = work / resource
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)
    nano4_native_update.load(destination, expected_sha256=package['sha256'])
    return dict(package_sha256=package['sha256'], image_sha256=manifest['sha256'],
                build_id=manifest['build_id'], recovery=package.get('recovery'))


def _stage_nano_install(work, source, updates):
    """Reject mixed installation/update releases before invoking the freezer."""
    if source is None:
        return None
    from tools.studio import nano4_native_initial as initial
    from tools.studio import nano4_native_update as update
    initial.require_stock_install()
    selected = initial.load(source)
    info = selected['identity']['os']
    pair = update._recovery(selected['files']['os/OS0.LOS'])
    if (info['profile'] != 'release' or pair is None or
            pair.get('apple_restoration_supported') is not True or
            selected['files']['os/OS0.LOS'].count(update.RELOCATION_FEATURE) != 1 or
            pair['fallback_sha256'] != selected['identity']['installation']['recovery_sha256']):
        raise ValueError('Nano stock setup needs a User OS with matching Recovery and Apple removal support')
    for candidate in updates:
        if candidate is not None and candidate['recovery'] != pair:
            raise ValueError('Nano installation and updates need the same Recovery pair')
    if updates[0] is not None and updates[0]['image_sha256'] != info['sha256']:
        raise ValueError('Nano installation and User update need the same OS image')
    destination = work / initial.BUNDLED_INSTALL
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)
    initial.load(destination, expected_sha256=selected['sha256'])
    return dict(package_sha256=selected['sha256'], image_sha256=info['sha256'],
                build_id=info['build_id'], recovery=pair)


def create(output, installer_output=None, *, nano_update=None, nano_developer_update=None,
           nano_install=None, include_nano_update=True):
    if os.name != "nt":
        raise ValueError("Build the Windows Media Manager on Windows.")
    output = Path(output).resolve()
    if output.exists():
        raise ValueError("Media Manager output already exists")
    if output.suffix.lower() != '.zip':
        raise ValueError('The portable Media Manager output must be a ZIP.')
    version = tomllib.loads((ROOT / 'config/system.toml').read_text(encoding='utf-8'))['system']['version']
    match = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)(?:[-+][A-Za-z0-9.-]+)?', version) if isinstance(version, str) else None
    if match is None or any(int(part) > 65535 for part in match.groups()):
        raise ValueError('The system version is not a supported Windows application version.')
    windows_version = tuple(int(part) for part in match.groups()) + (0,)
    if not all(path.is_file() for path in (ICON_PATH,
            ICON_PATH.with_name('linnet-icon.png'), ICON_PATH.with_name('linnet-setup.png'))):
        raise ValueError('Generate the app icon with: python -m tools.studio.media_icon')
    iscc = None
    if installer_output is not None:
        installer_output = Path(installer_output).resolve()
        if installer_output.suffix.lower() != '.exe' or installer_output.exists():
            raise ValueError('Choose a new EXE path for the Windows installer.')
        from tools.studio.inno_setup import compiler
        iscc = compiler()
        installer_output.parent.mkdir(parents=True, exist_ok=True)
    try:
        import PyInstaller  # noqa: F401
    except ImportError as error:
        raise RuntimeError("Install packaging support with: python -m pip install pyinstaller==6.22.3") from error
    output.parent.mkdir(parents=True, exist_ok=True)
    (ROOT / "out").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="media-package-", dir=ROOT / "out") as temporary:
        work = Path(temporary)
        update = _stage_nano_update(work, output.parent, nano_update, include_nano_update)
        developer_update = _stage_nano_update(work, output.parent, nano_developer_update,
                                              include_nano_update, profile='dev')
        if update and developer_update and update['recovery'] != developer_update['recovery']:
            raise ValueError('Nano User and Developer firmware need the same Recovery pair.')
        installation = _stage_nano_install(work, nano_install, (update, developer_update))
        version_resource = work / 'version.txt'
        strings = dict(CompanyName='Linnet contributors', FileDescription='Linnet Media Manager',
            FileVersion=version, InternalName='Linnet Media',
            LegalCopyright='Copyright (C) 2026 jspann21 and Linnet contributors.',
            OriginalFilename='Linnet Media.exe', ProductName='Linnet', ProductVersion=version)
        version_resource.write_text(
            'VSVersionInfo(ffi=FixedFileInfo(filevers=' + repr(windows_version) +
            ', prodvers=' + repr(windows_version) + ', mask=0x3f, flags=0, OS=0x40004, '
            'fileType=0x1, subtype=0, date=(0, 0)), kids=[StringFileInfo([StringTable('
            "'040904B0', [" + ', '.join('StringStruct(' + repr(key) + ', ' + repr(value) + ')'
                for key, value in strings.items()) + "])]), VarFileInfo([VarStruct('Translation', [1033, 1200])])])",
            encoding='utf-8')
        command = [sys.executable, "-m", "PyInstaller", "--noconfirm", "--clean", "--windowed",
                   "--onedir", "--name", "Linnet Media", "--paths", str(ROOT),
                   "--distpath", str(work / "dist"), "--workpath", str(work / "build"),
                   "--specpath", str(work), "--collect-all", "lz4", "--icon", str(ICON_PATH),
                   '--version-file', str(version_resource)]
        # Ship the private prebuilt consumer/cache without enabling the gated
        # Nano setup flow. Acceptance of a development ZIP remains separate
        # from ordinary firmware and from fresh device-maintenance admission.
        for module in ('tools.studio.nano4_prebuilt', 'tools.studio.nano4_setup_cache', 'tools.studio.nano4_setup',
                       'tools.studio.nano4_native_update','tools.studio.nano4_native_repair',
                       'tools.studio.nano4_native_cycle','tools.studio.nano4_bringup',
                       'tools.studio.nano4_bulk_update','tools.link.nano4_bulk',
                       'tools.studio.nano4_apple_storage','tools.studio.nano4_apple_restore',
                       'tools.studio.nano4_native_remove',
                       'tools.link.nano4_apple_storage','tools.link.nano4_apple_restore',
                       'tools.link.nano4_recovery_map',
                       'tools.studio.nano4_initial_parameters','tools.studio.nano4_initial_recovery',
                       'tools.studio.nano4_initial_relocation',
                       'tools.studio.nano4_native_initial','tools.studio.nano4_native_initial_cache',
                       'tools.studio.nano4_native_install','tools.studio.nano4_initial_maintenance',
                       'tools.studio.nano4_native_stage','tools.studio.nano4_stock','tools.studio.nano4_native_setup','tools.link.nano4_prefix',
                       'tools.studio.nano4_ram_entry','tools.link.nano4_initial_root',
                       'tools.link.nano4_initial_commission'):
            command += ['--hidden-import', module]
        for package in ("mutagen", "Pillow", "pyserial", "lz4", "PySide6",
                        "PySide6_Essentials", "PySide6_Addons", "shiboken6"):
            command += ["--copy-metadata", package]
        from tools.content.apple_font import PACKAGE_DIRECTORIES, check_packaged_assets
        check_packaged_assets(ROOT)
        for name in PACKAGE_DIRECTORIES:
            command += ["--add-data", str(ROOT / name) + os.pathsep + name]
        from tools.studio.game_build import build_library,library_files
        from tools.studio.targets import TARGETS
        prepared_games=work/'prepared-games'
        for target,spec in TARGETS.items():
            if not spec['capabilities'].get('games',False):continue
            built=ROOT/'out/game-packages'/target;build_library(target,built)
            destination=prepared_games/target;destination.mkdir(parents=True)
            for path in library_files(built,target):
                shutil.copy2(path,destination/path.name)
        command += ['--add-data',str(prepared_games)+os.pathsep+'resources/games']
        if installation is not None:
            from tools.studio import nano4_native_initial
            destination = work / nano4_native_initial.BUNDLED_INSTALL
            command += ['--add-data', str(destination) + os.pathsep + nano4_native_initial.BUNDLED_INSTALL.parent.as_posix()]
        if update is not None:
            from tools.studio import nano4_native_update
            destination = work / nano4_native_update.BUNDLED_UPDATE
            command += ['--add-data', str(destination) + os.pathsep +
                        nano4_native_update.BUNDLED_UPDATE.parent.as_posix()]
        if developer_update is not None:
            from tools.studio import nano4_native_update
            resource = nano4_native_update.BUNDLED_DEVELOPER_UPDATE
            command += ['--add-data', str(work / resource) + os.pathsep + resource.parent.as_posix()]
        command += ["--add-data", str(ROOT / "third_party/ipod_models") + os.pathsep + "third_party/ipod_models"]
        # Photo cache recipes inspect their rendering functions' source.
        command += ["--add-data", str(ROOT / "tools/content/photos.py") + os.pathsep + "tools/content",
                    "--add-data", str(ROOT / "tools/studio/media_desktop.qss") + os.pathsep + "tools/studio",
                    str(ROOT / "tools/studio/media_entry.py")]
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                                creationflags=subprocess.CREATE_NO_WINDOW)
        if result.returncode:
            raise RuntimeError("Media Manager packaging failed:\n" + result.stdout + result.stderr)
        # Qt on Windows imports the OS's unsuffixed ICU API. PyInstaller can
        # pick up an unrelated ICU build from PATH, whose versioned exports
        # break QtCore at startup. Let Windows supply its own ICU libraries.
        for library in (work / "dist/Linnet Media/_internal").glob("icu*.dll"):
            library.unlink()
        from tools.studio.apple_tools import distribution
        distribution(work / "dist/Linnet Media/_internal/apple-tools")
        from tools.studio.conversion_tools import distribution as conversion_distribution
        conversion_distribution(work / 'dist/Linnet Media/_internal/conversion-tools')
        from tools.content.aac_index import executable as aac_executable
        shutil.copy2(aac_executable(), work / 'dist/Linnet Media/_internal/aac-index.exe')
        from tools.content.mp3_index import executable as mp3_executable
        shutil.copy2(mp3_executable(), work / 'dist/Linnet Media/_internal/mp3-index.exe')
        from tools.content.ipvf_host import library_path as ipvf_host_library
        shutil.copy2(ipvf_host_library(), work / 'dist/Linnet Media/_internal/ipvf-host.dll')
        app = work / "dist/Linnet Media"
        if update is not None:
            # Both Windows distributions consume this same frozen resource tree.
            bundled = app / '_internal' / nano4_native_update.BUNDLED_UPDATE
            nano4_native_update.load(bundled, expected_sha256=update['package_sha256'])
        if developer_update is not None:
            bundled = app / '_internal' / nano4_native_update.BUNDLED_DEVELOPER_UPDATE
            nano4_native_update.load(bundled, expected_sha256=developer_update['package_sha256'])
        if installation is not None:
            from tools.studio import nano4_native_initial
            bundled = app / '_internal' / nano4_native_initial.BUNDLED_INSTALL
            nano4_native_initial.load(bundled, expected_sha256=installation['package_sha256'])
        shutil.copy2(ROOT / "docs/releases.md", app / "README.md")
        # Retain codec notices beside the native AAC/MP3 preparation helpers.
        # The matching complete source is distributed as a separate release asset.
        for path in (ROOT / "third_party").rglob("*"):
            if path.is_file() and (path.name.startswith(("LICENSE", "COPYING", "NOTICE", "PROVENANCE"))
                                   or "licenses" in path.parts or path.name.startswith("README")):
                destination = app / "notices" / path.relative_to(ROOT)
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, destination)
        if (ROOT / "LICENSE").is_file():
            shutil.copy2(ROOT / "LICENSE", app / "LICENSE")
        shutil.copy2(ROOT / 'NOTICE.txt', app / 'NOTICE.txt')
        installer = None
        if installer_output is not None:
            installer_dir = work / 'installer'
            command = [str(iscc), '/Qp', '/DPackageDir=' + str(app),
                '/DOutputDir=' + str(installer_dir), '/DOutputName=' + installer_output.stem,
                '/DAppVersion=' + version, '/DAppUserModelID=' + APP_USER_MODEL_ID,
                '/DAppVersionNumeric=' + '.'.join(str(part) for part in windows_version),
                str(ROOT / 'tools/studio/linnet_setup.iss')]
            result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True,
                encoding='utf-8', timeout=300, creationflags=subprocess.CREATE_NO_WINDOW)
            installer = installer_dir / installer_output.name
            if result.returncode or not installer.is_file():
                raise RuntimeError('Windows installer compilation failed:\n' + result.stdout + result.stderr)
        archive = work / "media.zip"
        with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED) as bundle:
            for path in sorted((work / "dist").rglob("*")):
                if path.is_file():
                    bundle.write(path, path.relative_to(work / "dist").as_posix())
        _publish(archive, output)
        if installer is not None:
            _publish(installer, installer_output)
    result = dict(archive=str(output), executable="Linnet Media/Linnet Media.exe")
    if installer_output is not None:
        result['installer'] = str(installer_output)
    if update is not None:
        result['nano_update'] = update
    if developer_update is not None:
        result['nano_developer_update'] = developer_update
    if installation is not None:
        result['nano_install'] = installation
    return result
