"""Normal native Nano removal through paired Recovery and the Apple filesystem.

All destructive native operations have separate one-shot journals. This owner
never replays an uncertain close, restoration or restart. Private file cleanup
starts only on independently discovered Apple storage with the same USB port,
FAT geometry and verified media contents.
"""
from pathlib import Path
import hashlib
import os
import secrets
import time

from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save

FORMAT = 'linnet-n58-native-removal-v1'
GEOMETRY = ('disk_bytes', 'sector_bytes', 'partition_offset', 'partition_bytes', 'volume_serial', 'filesystem')
MEDIA = ('Music', 'Photos', 'Videos', 'Notes', 'iPod_Control/Music')


def support(build_id, *, identity=None):
    """Check the bundled OS or an independently verified installed update."""
    if identity is not None:
        try:
            from tools.studio import nano4_native_media as media
            from tools.studio import nano4_native_update as update
            from tools.content.publish import _plain
            installed = media.require(identity)
            record = media._saved(installed['receipt'])
            native = record['native']
            slot = native['slots'][native['running_slot']]
            root = Path(identity['root']).resolve(strict=True)
            path = root/'.LINNET'/f"OS{native['running_slot']}.LOS"
            _plain(path, root)
            # Slots are fully allocated; only the authenticated image prefix
            # belongs to LNOS. Recheck bytes after media.require's file read.
            with path.open('rb') as source:
                image = source.read(slot['bytes'])
            info = update._image(image)
            pair = update._recovery(image)
            return bool(installed['build_id'] == build_id == info['build_id'] and
                info['sha256'] == slot['sha256'] and pair is not None and
                pair['fallback_sha256'] == native['recovery_sha256'] and
                pair.get('apple_restoration_supported') is True and
                image.count(update.RELOCATION_FEATURE) == 1)
        except (OSError, ValueError, RuntimeError, KeyError, TypeError, IndexError):
            return False

    from tools.studio.targets import ROOT
    from tools.studio.nano4_native_update import BUNDLED_DEVELOPER_UPDATE, BUNDLED_UPDATE, load
    for resource in (BUNDLED_UPDATE, BUNDLED_DEVELOPER_UPDATE):
        try:
            package, _ = load(ROOT/resource)
        except (OSError, ValueError, RuntimeError):
            continue
        if (package['manifest']['build_id'] == build_id and
                package.get('recovery', {}).get('apple_restoration_supported') is True and
                package.get('recovery_file_repair_supported') is True):
            return True
    return False


def _scope():
    return cache._scope().parent/'native-removals'


def _require_host_folder(folder, root):
    if folder.stat().st_dev == root.stat().st_dev or folder.drive.casefold() == root.drive.casefold():
        raise ValueError('The recovery backup must be on the computer, not on the Nano')


def _locations(identity):
    from tools.link.nano4_dfu import _query
    node = identity['usb_pnp_id']
    quoted = "'"+node.replace("'", "''")+"'"
    rows = _query('ConvertTo-Json -Compress -InputObject @((Get-PnpDeviceProperty '
        '-InstanceId '+quoted+' -KeyName DEVPKEY_Device_LocationPaths).Data)')
    if not rows or not all(isinstance(n, str) and n for n in rows):
        raise ValueError('The Nano physical USB port is unavailable')
    return sorted(n.upper() for n in rows)


def _apple(identity, expected, location):
    from tools.studio.nano4_native_media import is_stock_nano
    if (not is_stock_nano(identity) or
            any(identity.get(k) != expected.get(k) for k in GEOMETRY) or _locations(identity) != location):
        raise ValueError('The reconnected Apple Nano or FAT volume differs from this removal')


def _manifest(identity):
    from tools.content.guard import guarded_path, guard_volume, hash_file
    root = Path(identity['root']).resolve(strict=True)
    files = []
    folders = {}
    def walk_error(error):
        raise error
    for name in MEDIA:
        folder = root/name
        guarded_path(folder, root)
        folders[name] = folder.is_dir()
        if folder.exists() and not folder.is_dir():
            raise ValueError('A media folder has been replaced by a file')
        if not folder.is_dir():
            continue
        for directory, dirs, names in os.walk(folder, followlinks=False, onerror=walk_error):
            for child in dirs+names:
                guard_volume(identity)
                path = Path(directory)/child
                guarded_path(path, root)
                if path.is_file():
                    size = path.stat().st_size
                    files.append(dict(path=path.relative_to(root).as_posix(), bytes=size,
                        sha256=hash_file(path, size)))
    guard_volume(identity)
    return dict(folders=folders, files=sorted(files, key=lambda f:f['path'].casefold()))


def _verify_media(identity, baseline):
    from tools.content.guard import guarded_path, guard_volume, hash_file
    root = Path(identity['root']).resolve(strict=True)
    for name, present in baseline['folders'].items():
        path = root/name
        guarded_path(path, root)
        if present and not path.is_dir():
            raise ValueError('An original media folder is missing after Apple restoration: '+name)
    for entry in baseline['files']:
        guard_volume(identity)
        path = root/entry['path']
        guarded_path(path, root)
        if (not path.is_file() or path.stat().st_size != entry['bytes'] or
                hash_file(path, entry['bytes']) != entry['sha256']):
            raise ValueError('An original media file differs after Apple restoration: '+entry['path'])
    guard_volume(identity)


def _native(installation, recovery, progress, *, timeout=180):
    from tools.studio.media_link import discover
    deadline = time.monotonic()+timeout
    while time.monotonic() < deadline:
        rows = []
        for row in discover():
            if row.get('transport') != 'nano4-native' or row.get('identity', {}).get('target_id') != 'nano4g-n58s':
                continue
            state = row.get('native_recovery_state', {})
            if (bool(row.get('native_recovery')) == recovery and
                    (state.get('installation_id') if recovery else row.get('native_installation_id')) == installation):
                rows.append(row)
        if len(rows) > 1:
            raise ValueError('More than one Nano matches the saved installation')
        if rows:
            return rows[0]
        time.sleep(.5)
    raise TimeoutError('The same Nano Link connection has not returned; inspect the saved Nano operation')


def _apple_volume(expected, location, *, timeout=600):
    from tools.content.media_volume import discover, refresh
    from tools.studio.nano4_native_media import is_stock_nano
    deadline = time.monotonic()+timeout
    while time.monotonic() < deadline:
        matches = []
        try:
            devices = discover(detailed=True)['devices']
        except (OSError, ValueError, RuntimeError):
            time.sleep(.5)
            continue
        for identity in devices:
            if not is_stock_nano(identity):
                continue
            try:
                observed_location = _locations(identity)
            except (OSError, ValueError, RuntimeError):
                continue
            if observed_location != location:
                continue
            # A changed volume on the selected physical Nano is a concrete
            # refusal, rather than ten minutes of unexplained discovery wait.
            _apple(identity, expected, location)
            matches.append(identity)
        if len(matches) > 1:
            raise ValueError('More than one Apple Nano matches this removal')
        if matches:
            try:
                current = refresh(matches[0])
            except RuntimeError as error:
                if not str(error).startswith('iPod identity inspection failed: Disk identity unavailable'):
                    raise
                # USB discovery can precede the returning disk's identity.
                # Keep observing within this deadline; removal was already
                # accepted and must not be submitted again.
                time.sleep(.5)
                continue
            except OSError:
                time.sleep(.5)
                continue
            _apple(current, expected, location)
            return current
        time.sleep(.5)
    raise TimeoutError('Apple storage has not returned. No startup or restoration request has been repeated')


def _private(identity, stamp=None):
    from tools.content.guard import guarded_path, guard_volume
    from tools.studio.installer import _private_stamp
    root = Path(identity['root']).resolve(strict=True)
    private = root/'.LINNET'
    guard_volume(identity)
    guarded_path(private, root)
    if not private.is_dir() or (stamp is not None and _private_stamp(private) != stamp):
        raise ValueError('The Linnet directory changed during removal')
    def walk_error(error):
        raise error
    for directory, dirs, files in os.walk(private, followlinks=False, onerror=walk_error):
        for name in dirs+files:
            guarded_path(Path(directory)/name, root)
    trash = private/'TRASH'
    guarded_path(trash, root)
    if trash.exists() and (not trash.is_dir() or any(trash.iterdir())):
        raise ValueError('Restore or empty Trash before removing Linnet')
    return root, private


def remove(identity, *, progress=lambda message: None, instruction=lambda event: None):
    from tools.content.media_volume import refresh
    from tools.content.guard import guarded_path, guard_volume, hash_file
    from tools.content.publish import _exclusive
    from tools.studio import nano4_native_media as media
    from tools.studio.installer import _private_stamp, _remove_private_tree, _verify_uninstall
    from tools.studio.nano4_native_cycle import open_recovery
    from tools.studio.nano4_apple_storage import prepare_storage
    from tools.studio.nano4_apple_restore import restore_boot
    from tools.link.eject import eject
    from tools.link.nano4_dfu import _location
    from tools.link.campaign import connect
    from tools.link.nano4_apple_restore import observe as restoration_state
    from tools.link.session import AmbiguousCommand
    from tools.studio.nano4_apple_storage import IDENTITY
    current = refresh(identity)
    installed = media.require(current)
    if not support(installed['build_id'], identity=current):
        raise ValueError('Update this Nano to the matching Apple-restoration build before removing Linnet')
    folder = _scope()/installed['installation_id']/secrets.token_hex(16)
    cache._guard(folder)
    folder.mkdir(parents=True, exist_ok=False)
    journal = folder/'remove.json'
    state = dict(format=FORMAT, phase='checking', identity=current, installation_id=installed['installation_id'],
        automatic_mutation_replay=False, installation_removed=False, apple_startup_verified=False)
    def save(phase=None, **values):
        if phase is not None:
            state['phase'] = phase
        state.update(values)
        _save(journal, state, durable=True)
    save()
    try:
        progress('Checking the Nano media and saving its recovery file on this computer…')
        with _exclusive(current):
            current = refresh(current)
            root, private = _private(current)
            _require_host_folder(folder, root)
            state['private_stamp'] = _private_stamp(private)
            state['media'] = _manifest(current)
            recovery = private/'RECOVERY.LOS'
            guarded_path(recovery, root)
            with recovery.open('rb') as source:
                data = source.read(0x100081)
            if not 132 <= len(data) <= 0x100080:
                raise ValueError('The Nano recovery file has an invalid extent')
            handoff = media._saved(installed['receipt'])
            if hashlib.sha256(data).hexdigest() != handoff['native']['recovery_sha256']:
                raise ValueError('The on-device recovery file changed before removal')
            backup = folder/'RECOVERY.LOS'
            with backup.open('xb') as output:
                output.write(data)
                output.flush()
                os.fsync(output.fileno())
            if hash_file(backup, len(data)) != hashlib.sha256(data).hexdigest():
                raise OSError('The computer recovery copy failed verification')
            save('checked', recovery_backup=str(backup), geometry={k:current[k] for k in GEOMETRY})
        progress('Ejecting native storage before opening Nano recovery…')
        guard_volume(current)
        from tools.studio.nano4_native_msc import media_state, maintain
        window = media_state(current)
        if window.get('full_drain_supported'):
            maintenance = folder/'pre-eject-drain.json'
            save('pre-eject-drain-attempted', pre_eject_maintenance=str(maintenance))
            progress('Finishing Nano storage changes before Apple restoration…')
            drained = maintain(current, 0, maintenance, progress=progress, eject_after=True)
            if not drained.get('passed') or not drained.get('full_drain_verified') or not drained.get('link_reconnected'):
                raise RuntimeError('Nano storage has no verified drain and eject handoff')
            ejected = dict(ejected=True, method='locked-native-drain', link_reconnected=True,
                           maintenance=str(maintenance))
            connection = drained['link_connection']
        else:
            save('eject-attempted')
            ejected = eject(current['disk_number'], current['disk_serial'], wait_link=False)
            connection = _native(installed['installation_id'], False, progress)
        save('native-storage-ejected', eject=ejected)
        if connection.get('native_installation_id') != installed['installation_id']:
            raise ValueError('The selected Nano changed after ejecting its storage')
        from tools.studio.nano4_native_relocation import repair as repair_recovery_file
        save('recovery-file-inspection-attempted')
        placement = repair_recovery_file(connection, folder/'recovery-file-repair.json', progress=progress)
        if not placement.get('passed'):
            raise RuntimeError('The Nano recovery file has no verified removal placement')
        connection = placement['connection']
        save('recovery-file-ready', recovery_file_repair=placement)
        location = _location(connection['port'].removeprefix('apple:'))
        save('recovery-entry-attempted', usb_location=location)
        cycle = open_recovery(connection, progress=progress)
        save('recovery-ready', recovery_cycle=cycle)
        connection = _native(installed['installation_id'], True, progress)
        return _finish_removal(state, journal, folder, connection, save, progress)
    except Exception as error:
        save('inspection-required', failed_phase=state['phase'], error=str(error))
        raise


def _finish_removal(state, journal, folder, connection, save, progress):
    """Shared one-shot Apple restoration after independently verified Recovery."""
    from tools.content.media_volume import refresh
    from tools.content.publish import _exclusive
    from tools.studio.installer import _remove_private_tree, _verify_uninstall
    from tools.studio.nano4_apple_storage import prepare_storage, IDENTITY
    from tools.studio.nano4_apple_restore import restore_boot, _saved as saved_restoration
    from tools.link.nano4_dfu import _location
    from tools.link.campaign import connect
    from tools.link.nano4_apple_restore import observe as restoration_state
    from tools.link.session import AmbiguousCommand
    location = state['usb_location']
    if _location(connection['port'].removeprefix('apple:')) != location:
        raise ValueError('The Nano physical port changed before removal')
    if state.get('storage_transaction'):
        from tools.studio.nano4_apple_storage import inspect_saved
        closed = inspect_saved(state['storage_transaction'], connection, progress=progress)
    else:
        save('storage-close-attempted')
        closed = prepare_storage(connection, progress=progress,
            receipt=lambda path:save(storage_transaction=path))
    save('storage-closed', storage_close=closed)
    restored = restore_boot(closed['transaction'], connection, progress=progress,
        receipt=lambda path:save('boot-restoration-attempted', restoration_transaction=path))
    save('boot-blocks-verified', boot_restoration=restored)
    from tools.studio.nano4_apple_restore import _saved as saved_restoration
    restore_record = saved_restoration(restored['transaction'])
    session, _, native_identity = connect(port=connection['port'], deadline_seconds=10)
    try:
        if any(native_identity.get(k) != restore_record['identity'].get(k) for k in IDENTITY):
            raise ValueError('Recovery changed before Apple startup')
        deadline = time.monotonic()+180
        while True:
            observed = restoration_state(session, native_identity, request=bytes.fromhex(restore_record['request']))
            if observed['state'] != 2:
                raise ValueError('Apple boot restoration no longer has its complete verification')
            if observed['can_restart']:
                break
            if time.monotonic() >= deadline:
                raise TimeoutError('Unlock the Nano Hold switch before finishing Apple startup')
            progress('Unlock the Nano Hold switch to start Apple software. Keep USB connected.')
            time.sleep(.5)
        save('Apple-restart-attempted', restoration=observed)
        progress('Starting the restored Apple software…')
        try:
            session.reboot('normal')
        except AmbiguousCommand as error:
            save('Apple-restart-acknowledgement-uncertain', restart_detail=str(error))
    finally:
        session.close()
    apple = _apple_volume(state['geometry'], location)
    save('Apple-storage-observed', apple_identity=apple, apple_startup_verified=True)
    progress('Verifying the original media through Apple storage…')
    _verify_media(apple, state['media'])
    save('media-verified')
    with _exclusive(apple):
        apple = refresh(apple)
        _apple(apple, state['geometry'], location)
        root, private = _private(apple, state['private_stamp'])
        save('private-cleanup-attempted')
        progress('Removing Linnet software and settings. Your media folders are kept…')
        _remove_private_tree(private, root, apple)
        folders = {name:present for name,present in state['media']['folders'].items() if '/' not in name}
        cleanup = _verify_uninstall(apple, folders, progress)
    save('complete', cleanup=cleanup, installation_removed=True, finished_identity=apple)
    return dict(passed=True, previous='apple', media_preserved=True, apple_startup_verified=True,
        installation_removed=True, transaction=str(journal), reconnected_identity=apple,
        requires_safe_eject=True, summary='Apple startup restored and Linnet removed. Your media folders were verified and kept.')


def _resume_record(path):
    from tools.studio.nano4_prebuilt import _json
    from tools.studio.nano4_native_media import _digest
    path = Path(path); cache._guard(path)
    if (path.name != 'remove.json' or path.parent.parent.parent.resolve() != _scope().resolve() or
            not _digest(path.parent.parent.name)):
        raise ValueError('Choose a saved Nano removal in its original computer cache')
    state = _json(cache._read(path, 1024*1024))
    phase = state.get('failed_phase') if state.get('phase') == 'inspection-required' else state.get('phase')
    if (state.get('format') != FORMAT or state.get('installation_id') != path.parent.parent.name or
            state.get('automatic_mutation_replay') is not False or phase not in ('recovery-ready', 'storage-close-attempted', 'storage-closed') or
            state.get('installation_removed') is not False or state.get('apple_startup_verified') is not False or
            any(k in state for k in ('restoration_transaction',
                                    'boot_restoration', 'restoration', 'apple_identity', 'finished_identity'))):
        raise ValueError('This removal needs inspection; no storage or restoration request will be repeated')
    cycle = state.get('recovery_cycle', {}); native = cycle.get('storage', {})
    if (not cycle.get('passed') or cycle.get('identity', {}).get('target_id') != 'nano4g-n58s' or
            cycle.get('identity', {}).get('image_kind') != 'boot' or
            native.get('installation_id') != state['installation_id'] or not native.get('native_recovered') or
            not native.get('mirrors_pristine') or native.get('root_masks') != 0x707 or
            native.get('error') or native.get('unsafe') or native.get('attempt_pending') or
            not native.get('apple_boot_restoration_supported') or not native.get('apple_storage_preparation_supported') or
            not isinstance(state.get('usb_location'), list) or not state['usb_location'] or
            set(state.get('geometry', {})) != set(GEOMETRY) or not isinstance(state.get('media'), dict) or
            not isinstance(state.get('private_stamp'), list)):
        raise ValueError('Saved Nano removal has no complete verified Recovery handoff')
    if phase == 'recovery-ready':
        if 'storage_transaction' in state or 'storage_close' in state:
            raise ValueError('Recovery continuation cannot repeat an existing storage close')
    else:
        from tools.studio.nano4_apple_storage import _saved as saved_storage, IDENTITY
        child = saved_storage(state.get('storage_transaction', ''))
        if (child['port'] != state.get('recovery_file_repair', {}).get('connection', {}).get('port') or
                any(child['identity'].get(k) != cycle['identity'].get(k) for k in IDENTITY) or
                any(child['before'].get(k) != native.get(k) for k in
                    ('installation_id', 'root_sha256', 'root_generation', 'boot_generation',
                     'source_epoch', 'active_recovery_build_id', 'recovery_sha256')) or
                child['before']['installation_id'] != state['installation_id']):
            raise ValueError('Accepted storage close does not belong to this saved Recovery handoff')
    backup = Path(state.get('recovery_backup', ''))
    if backup != path.parent/'RECOVERY.LOS':
        raise ValueError('Saved recovery backup is outside this removal')
    data = cache._read(backup, 0x100080)
    if hashlib.sha256(data).hexdigest() != native.get('recovery_sha256'):
        raise ValueError('Saved recovery backup no longer matches this installation')
    return path, state


def resume(path, *, progress=lambda message: None, instruction=lambda event: None):
    """Continue the exact Recovery handoff or observe its accepted storage close.

    A completed drain and reboot are never repeated. Later uncertain native
    operations remain observation-only in their own saved operation tools.
    """
    path, state = _resume_record(path)
    with cache._exclusive(path.parent):
        path, state = _resume_record(path)
        connection = _native(state['installation_id'], True, progress)
        expected = state['recovery_cycle']; current = connection.get('native_recovery_state', {})
        identity_keys = ('target_id', 'profile', 'image_kind', 'build_id', 'generation')
        native_keys = ('installation_id', 'recovery_build_id', 'recovery_sha256', 'active_recovery_build_id',
                       'root_generation', 'root_sha256', 'root_masks', 'boot_generation', 'source_epoch',
                       'attempts', 'confirmed_slot', 'candidate_slot', 'ownership', 'phase', 'error',
                       'unsafe', 'attempt_pending', 'native_recovered', 'mirrors_pristine',
                       'apple_boot_restoration_supported', 'apple_storage_preparation_supported')
        phase = state.get('failed_phase') if state['phase'] == 'inspection-required' else state['phase']
        if phase != 'recovery-ready':
            # The existing accepted child is read by its exact nonce below.
            # Its progress may legitimately change Root and mapper epochs.
            native_keys = ('installation_id', 'recovery_build_id', 'recovery_sha256',
                           'active_recovery_build_id', 'boot_generation', 'attempts',
                           'confirmed_slot', 'candidate_slot', 'attempt_pending', 'error', 'unsafe')
        if (any(connection.get('identity', {}).get(k) != expected['identity'].get(k) for k in identity_keys) or
                any(current.get(k) != expected['storage'].get(k) for k in native_keys)):
            raise ValueError('The Nano Recovery or startup records changed; removal was not resumed')
        def save(phase=None, **values):
            if phase is not None:state['phase'] = phase
            state.update(values); _save(path, state, durable=True)
        try:
            progress('Continuing removal from verified Nano recovery. Keep USB connected…')
            save(phase, resumed=True)
            return _finish_removal(state, path, path.parent, connection, save, progress)
        except Exception as error:
            save('inspection-required', failed_phase=state['phase'], error=str(error)); raise


def pending(*, installation_id):
    """List only resumable removals for the selected Recovery installation."""
    from tools.studio.nano4_native_media import _digest
    if not _digest(installation_id):
        return []
    folder = _scope()/installation_id; cache._guard(folder)
    if not folder.exists():return []
    found = []
    for path in folder.glob('*/remove.json'):
        try:
            path, state = _resume_record(path)
            found.append(dict(transaction=str(path), installation_id=installation_id,
                              label='Continue removing Linnet · '+installation_id[:8]))
        except (OSError, ValueError, KeyError, TypeError):
            continue
    return sorted(found, key=lambda row:Path(row['transaction']).stat().st_mtime_ns, reverse=True)
