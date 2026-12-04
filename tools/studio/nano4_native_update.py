"""Private Windows native Nano update package and one-shot coordinator.

No compiler, serial binding, initial installation or Apple/ACTIVE close route.
A saved transaction is evidence for inspection, never permission to replay it.
"""
from contextlib import ExitStack
import hashlib
import io
import json
from pathlib import Path
import secrets
import stat
import struct
import time
import zipfile

from tools.inspect.image import inspect
from tools.studio.nano4_recovery_package import _read

FORMAT = 'linnet-n58-private-native-update-v1'
KEYS = {'format', 'target_id', 'development_only', 'hardware_qualified',
        'ordinary_installation', 'bytes', 'build_id', 'sha256', 'profile'}
MAX_BYTES = 0x420000
TRANSACTION = 'linnet-n58-native-update-transaction-v1'
BUNDLED_UPDATE = Path('resources/nano4g-n58s/player-update.zip')
BUNDLED_DEVELOPER_UPDATE = BUNDLED_UPDATE.with_name('developer-update.zip')
OS_PROFILES = ('release', 'dev')
RECOVERY_LOADER = b'LNN4RUL1' + struct.pack('<4I', 1, 24, 1285, 0)
OS_RECOVERY_LOADER = b'LNN4ORL1' + struct.pack('<4I', 1, 24, 1285, 0)
RECOVERY_RECORD = b'LNN4RUP1' + struct.pack('<2I', 1, 96)
APPLE_RESTORE_FEATURE = b'LNN4ARF1' + struct.pack('<6I', 1, 32, 1285, 3, 0, 0)
RELOCATION_FEATURE = b'LNN4RLF1' + struct.pack('<6I', 1, 32, 1285, 1, 0, 0)


def _scope():
    from tools.studio import nano4_setup_cache as cache
    return cache._scope().parent/'native-updates'


def _update_owner(installation_id):
    """Serialize cooperating installed-update jobs across USB mode changes."""
    from tools.studio import nano4_setup_cache as cache
    if (not isinstance(installation_id, str) or len(installation_id) != 64 or
            installation_id in ('0'*64, 'f'*64) or
            any(c not in '0123456789abcdef' for c in installation_id)):
        raise ValueError('Invalid Nano installation identity')
    directory = _scope().parent / 'native-update-owners' / installation_id
    cache._guard(directory)
    directory.mkdir(parents=True, exist_ok=True)
    return cache._exclusive(directory)


def _manifest_profile(image):
    profile = image.get('profile')
    return profile if set(image) == KEYS and profile in OS_PROFILES else None


def _saved(path):
    """Validate saved evidence without treating it as physical admission."""
    from tools.studio import nano4_setup_cache as cache
    raw = cache._read(path, 1024*1024)
    def pairs(items):
        result = {}
        for key,value in items:
            if key in result:
                raise ValueError('Duplicate saved native update field')
            result[key] = value
        return result
    state = json.loads(raw,object_pairs_hook=pairs)
    if (not isinstance(state,dict) or state.get('format')!=TRANSACTION or
            state.get('target_id')!='nano4g-n58s' or state.get('automatic_mutation_replay') is not False or
            type(state.get('installation_complete')) is not bool):
        raise ValueError('Invalid saved native update transaction')
    image = state.get('image')
    if (not isinstance(image,dict) or not _manifest_profile(image) or image.get('format')!=FORMAT or
            image.get('target_id')!='nano4g-n58s' or image.get('development_only') is not True or
            image.get('hardware_qualified') is not False or image.get('ordinary_installation') is not False or
            type(image.get('bytes')) is not int or not 192<=image['bytes']<=0x400000):
        raise ValueError('Invalid saved native update image')
    def digest(value):
        return (isinstance(value,str) and len(value)==64 and
                all(c in '0123456789abcdef' for c in value) and value not in ('0'*64,'f'*64))
    before = state.get('previous_storage',{})
    previous = state.get('previous_identity',{})
    if (not isinstance(before,dict) or not isinstance(previous,dict) or
            not all(digest(value) for value in (image.get('sha256'),image.get('build_id'),
                state.get('package_sha256'),before.get('installation_id'),before.get('root_sha256'))) or
            type(before.get('boot_generation')) is not int or not 0<=before['boot_generation']<0xfffffffd or
            before.get('confirmed_slot') not in (0,1) or previous.get('target_id')!='nano4g-n58s' or
            previous.get('image_kind')!='os' or not digest(previous.get('build_id')) or
            not digest(previous.get('image_sha256')) or type(previous.get('generation')) is not int):
        raise ValueError('Saved update lacks an exact installation and startup binding')
    return state


def pending():
    """List interrupted one-shot jobs; listing never opens a USB device."""
    root = _scope()
    from tools.studio import nano4_setup_cache as cache
    cache._guard(root)
    found = []
    for path in root.glob('*/update.json'):
        try:
            state = _saved(path)
            if (state['installation_complete'] or state.get('phase') in
                    ('prepared','checked','cancelled-before-admission')):
                continue
            found.append(dict(transaction=str(path),
                label='Native Nano update · '+state['image']['build_id'][:12],
                installation_id=state['previous_storage']['installation_id'],modified=path.stat().st_mtime_ns))
        except (OSError,ValueError,TypeError):
            continue
    return sorted(found,key=lambda item:item['modified'],reverse=True)


def _verify_fallback(before, current):
    slot = before['confirmed_slot']
    if current['slots'][slot] != before['slots'][slot]:
        raise RuntimeError('Nano update changed the previous confirmed OS slot')


def resume(path,connection,*,progress=lambda message:None,cancelled=lambda:False):
    """Inspect an interrupted job and finish only a live, verified OFFER.

    Never upload, resubmit an update or infer completion from a saved phase.
    A fresh same-installation OFFER and the exact previous running image are
    required before normal restart. A new healthy boot is checked independently.
    """
    from tools.link.campaign import connect
    from tools.link.nano4_native_startup import wait_ready
    from tools.link.identity import decode
    from tools.link.nano4_link import storage_state,native_update_state
    from tools.link.session import AmbiguousCommand
    from tools.studio.installer import _save
    state = _saved(path)
    if (connection.get('transport')!='nano4-native' or connection.get('native_storage') is not True or
            not connection.get('port') or state['installation_complete']):
        raise ValueError('Select an interrupted update and its connected native Nano')
    previous=state['previous_identity'];before=state['previous_storage'];image=state['image']
    if connection.get('native_installation_id') != before['installation_id']:
        raise ValueError('This saved update belongs to a different Nano installation')
    expected=dict(target_id='nano4g-n58s',profile=_manifest_profile(image),build_id=image['build_id'],sha256=image['sha256'])
    def save(phase,**values):
        state.update(phase=phase,**values)
        _save(Path(path),state,durable=True)
    def complete(ready):
        native=ready.get('native_storage',{})
        if (not native.get('startup_confirmed') or not native.get('native_write_candidate_ready') or
                native.get('installation_id')!=before['installation_id'] or
                native.get('confirmed_slot')!=(before['confirmed_slot']^1) or
                ready['identity']['image_sha256']!=image['sha256']):
            raise RuntimeError('Saved native update startup has not been confirmed')
        _verify_fallback(before, native)
        save('complete',installation_complete=True,ready=ready)
        return dict(passed=True,summary='Native Nano update and persistent startup verified.',transaction=str(path),ready=ready,hardware_qualified=False)
    if cancelled():
        raise RuntimeError('Saved native update check cancelled')
    progress('Checking the saved update against the connected Nano…')
    session=None
    owner=ExitStack()
    try:
        owner.enter_context(_update_owner(before['installation_id']))
        if _saved(path)!=state:
            raise ValueError('The saved Nano update changed. Refresh before inspecting it.')
        session,_,identity=connect(port=connection['port'],deadline_seconds=10)
        current=storage_state(session,identity)
        if current['installation_id']!=before['installation_id']:
            raise ValueError('This saved update belongs to a different Nano installation')
        if (identity['build_id']==image['build_id'] and identity['image_sha256']==image['sha256'] and
                identity['generation']==before['boot_generation']+2 and identity['healthy'] and
                current['state']==1 and current['startup_confirmed'] and current['native_write_candidate_ready']):
            return complete(dict(identity=identity,native_storage=current,ready=True))
        if any(identity[key]!=previous[key] for key in ('target_id','image_kind','build_id','generation','image_sha256')):
            raise ValueError('The running Nano image differs from this saved update; inspect recovery before continuing')
        accepted=dict(slot=before['confirmed_slot']^1,bytes=image['bytes'],build_id=image['build_id'],
            image_sha256=image['sha256'],installation_id=before['installation_id'])
        observed=native_update_state(session,identity,expected=accepted)
        if observed['state']!=2:
            save('inspection-required',observation=observed)
            summary={0:'The previous OS is running; this update has not been confirmed.',
                1:'The Nano is still writing its update. Keep USB connected and check again.',
                3:'The Nano stopped its update. Recovery inspection is required.'}[observed['state']]
            return dict(passed=False,summary=summary,transaction=str(path),hardware_qualified=False)
        _verify_fallback(before, observed['storage'])
        refreshed=decode(session.hello())
        if refreshed!=identity and any(refreshed[key]!=identity[key] for key in
                ('target_id','image_kind','build_id','generation','image_sha256')):
            raise ValueError('Nano startup changed while checking its completed update')
        if not refreshed['capabilities']&8:
            raise RuntimeError('The verified native update is not ready for a normal restart')
        if cancelled():
            raise RuntimeError('Saved native update check cancelled before restart')
        save('resume-restart-attempted',observation=observed)
        progress('Restarting the verified update from the installed bootloader…')
        try:
            session.reboot('normal')
        except AmbiguousCommand as error:
            save('restart-ack-uncertain',detail=str(error))
        session.close();session=None
        ready=wait_ready(port=connection['port'],expected=expected,
            generation=observed['storage']['boot_generation']+1,
            installation_id=before['installation_id'],recovery_build_id=before['recovery_build'],
            recovery_sha256=before['recovery_sha256'],progress=progress,
            observation=state.setdefault('startup_observation',{}),save=lambda:_save(Path(path),state,durable=True))
        return complete(ready)
    finally:
        try:
            if session is not None:
                session.close()
        finally:
            owner.close()


def _hold_interrupted_recovery(session,identity,live,*,state,journal,progress):
    """Keep the already-running recovery available for inspection, once.

    This only latches the dedicated kernel in RAM. It submits no reset, image,
    repair claim or NAND operation and never replays an uncertain selection.
    """
    from tools.link.nano4_link import recovery_job_state,select_recovery
    from tools.link.session import AmbiguousCommand,DeviceError
    from tools.studio.installer import _save
    record=state.setdefault('interruption',{})
    record.update(identity=identity,recovery=live)
    _save(journal,state,durable=True)
    if record.get('selection_attempted'):return
    job=recovery_job_state(session,identity)
    if job['state']==1:
        record['recovery_held']=True;_save(journal,state,durable=True);return
    if job['state']!=0:return
    record['selection_attempted']=True;_save(journal,state,durable=True)
    progress('The update entered recovery. Preserving recovery for inspection…')
    try:select_recovery(session,identity)
    except AmbiguousCommand as error:
        record.update(selection_ack_uncertain=True,detail=str(error))
    except DeviceError as error:
        record.update(selection_explicitly_refused=True,detail=str(error))
    else:record['recovery_held']=True
    _save(journal,state,durable=True)
    if record.get('recovery_held'):
        from tools.link.nano4_native_os import read_retained_faults
        faults = read_retained_faults(session, state['previous_identity'])
        if faults:
            record['previous_os_faults'] = faults
            _save(journal,state,durable=True)


def _image(data):
    if not isinstance(data, bytes) or not 192 <= len(data) <= 0x400000:
        raise ValueError('Invalid native update image extent')
    info = inspect(data)
    abi = (b'LNN4OSR4' + struct.pack('<4I', 1, 64, 1285, 1) +
           bytes.fromhex(info['build_id']) + bytes(8))
    if (info['target_id'] != 'nano4g-n58s' or info['profile'] not in OS_PROFILES or
            info['build_id'] in ('0'*64, 'f'*64) or data[128:].count(abi) != 1):
        raise ValueError('Select a Root-aware native Nano OS')
    return info


def recovery_record(fallback, replacement):
    """Build data for an OS slot backed by the exact installed Recovery loader."""
    from tools.studio.nano4_recovery_package import load as load_recovery
    base, base_data = load_recovery(fallback)
    next_recovery, data = load_recovery(replacement)
    from tools.studio.nano4_initial_quarantine import extract as quarantine_record, admission_mode
    if quarantine_record(base_data) != quarantine_record(data):
        raise ValueError('Native fallback and paired Recovery storage exclusions differ')
    if admission_mode(base_data) != admission_mode(data):
        raise ValueError('Native fallback and paired Recovery admission modes differ')
    if (base.get('native_boot_candidate') is not True or
            next_recovery.get('native_boot_candidate') is not True or data.count(RECOVERY_LOADER) != 1):
        raise ValueError('Select a native fallback and a Recovery image with the update loader')
    if base['sha256'] == next_recovery['sha256']:
        raise ValueError('Select a different Recovery build for the update slot')
    header = (RECOVERY_RECORD + struct.pack('<2I', len(data), 0) +
              bytes.fromhex(base['sha256']) + bytes.fromhex(next_recovery['sha256']) + bytes(8))
    return header + data


def _recovery(data):
    offset = 128
    selected = None
    while (offset := data.find(RECOVERY_RECORD, offset)) != -1:
        if offset % 4:
            offset += 1
            continue
        if data[128:offset].count(OS_RECOVERY_LOADER) != 1:
            raise ValueError('The paired Nano OS cannot launch its Recovery')
        if selected is not None or len(data) - offset < 96:
            raise ValueError('Ambiguous or truncated Recovery update record')
        length, reserved = struct.unpack_from('<2I', data, offset + 16)
        end = offset + 96 + length
        if (not 132 <= length <= 0x100080 or reserved or end != len(data) or
                any(data[offset+88:offset+96])):
            raise ValueError('Invalid Recovery update record')
        fallback = data[offset+24:offset+56].hex()
        expected = data[offset+56:offset+88].hex()
        image = data[offset+96:end]
        info = inspect(image)
        if (fallback == expected or fallback in ('0'*64, 'f'*64) or
                info['sha256'] != expected or info['target_id'] != 'nano4g-n58s' or
                info['profile'] != 'release' or info['load_address'] != 0x08000000 or
                info['entry_address'] != 0x08000000 or image.count(RECOVERY_LOADER) != 1):
            raise ValueError('Invalid Recovery update image or fallback binding')
        selected = dict(fallback_sha256=fallback, sha256=expected, build_id=info['build_id'], bytes=length)
        features = image.count(APPLE_RESTORE_FEATURE)
        if features > 1:
            raise ValueError('Ambiguous Apple restoration capability declaration')
        if features:
            selected['apple_restoration_supported'] = True
        offset = end
    return selected


def _validate(manifest, data):
    if (not isinstance(manifest, dict) or not _manifest_profile(manifest) or manifest['format'] != FORMAT or
            manifest['target_id'] != 'nano4g-n58s' or manifest['development_only'] is not True or
            manifest['hardware_qualified'] is not False or manifest['ordinary_installation'] is not False or
            type(manifest['bytes']) is not int or manifest['bytes'] != len(data) or
            manifest['sha256'] != hashlib.sha256(data).hexdigest()):
        raise ValueError('Invalid private native update manifest')
    from tools.studio.nano4_initial_quarantine import admission_mode, require_portable_image
    require_portable_image(data)
    info = _image(data)
    recovery = _recovery(data)
    if (admission_mode(data, paired=True) != 'device-vfl' or recovery is None or
            not recovery.get('apple_restoration_supported') or data.count(RELOCATION_FEATURE) != 1):
        raise ValueError('Select a current Nano OS with device-local NAND checks and Apple restoration')
    if (manifest['build_id'] != info['build_id'] or _manifest_profile(manifest) != info['profile']):
        raise ValueError('Native update build identity or profile differs')
    return info, recovery


def create(build_report, output):
    """Developer packaging only; the resulting ZIP needs no compiler to use."""
    from tools.studio.targets import ROOT
    report = json.loads(_read(build_report, 8*1024*1024))
    if (report.get('bringup_only') is not True or report.get('native_storage_candidate') is not True or
            report.get('native_link_candidate') is not True or report.get('kind') != 'os'):
        raise ValueError('Select an explicit native storage OS build')
    data = _read(ROOT/report['artifacts']['los'], 0x400000)
    manifest = dict(format=FORMAT, target_id='nano4g-n58s', development_only=True,
        hardware_qualified=False, ordinary_installation=False, bytes=len(data),
        build_id=report['build_id'], sha256=report['native_link_image_sha256'], profile=report['profile'])
    _validate(manifest, data)
    destination = Path(output)
    if destination.is_symlink() or destination.exists():
        raise ValueError('Choose a new native update ZIP')
    with zipfile.ZipFile(destination, 'x') as archive:
        for name, payload in (('manifest.json', json.dumps(manifest, sort_keys=True)+'\n'), ('OS.LOS', data)):
            entry = zipfile.ZipInfo(name)  # Fixed ZIP epoch makes repeated builds byte-identical.
            entry.create_system = 3
            entry.external_attr = (stat.S_IFREG | 0o644) << 16
            archive.writestr(entry, payload, compress_type=zipfile.ZIP_DEFLATED, compresslevel=6)
    return load(destination)[0]


def load(path, *, expected_sha256=None):
    raw = _read(path, MAX_BYTES)
    digest = hashlib.sha256(raw).hexdigest()
    if expected_sha256 is not None and expected_sha256 != digest:
        raise ValueError('Selected native update ZIP changed')
    try:
        manifest, data = _unpack(raw)
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError) as error:
        raise ValueError('Invalid native update ZIP: '+str(error)) from error
    info, recovery = _validate(manifest, data)
    package = dict(manifest=manifest, sha256=digest, name=Path(path).name, profile=info['profile'],
                   recovery_file_repair_supported=True, recovery=recovery)
    return package, data


def _unpack(raw):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError('Duplicate native update manifest key')
            result[key] = value
        return result
    with zipfile.ZipFile(io.BytesIO(raw)) as archive:
        entries = archive.infolist()
        if len(entries) != 2 or {entry.filename for entry in entries} != {'manifest.json', 'OS.LOS'}:
            raise ValueError('Unexpected native update ZIP members')
        for entry in entries:
            mode = entry.external_attr >> 16
            if (entry.is_dir() or entry.flag_bits & 1 or stat.S_ISLNK(mode) or
                    (stat.S_IFMT(mode) and not stat.S_ISREG(mode)) or
                    entry.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED) or
                    not 1 <= entry.file_size <= (65536 if entry.filename == 'manifest.json' else 0x400000)):
                raise ValueError('Invalid native update ZIP member bounds or type')
        manifest = json.loads(archive.read('manifest.json'), object_pairs_hook=pairs,
            parse_constant=lambda value: (_ for _ in ()).throw(ValueError('Invalid JSON number')))
        data = archive.read('OS.LOS')
    return manifest, data


def require_matching_recovery(package, storage):
    if package['recovery']['fallback_sha256'] != storage.get('recovery_sha256'):
        raise ValueError('This Nano OS requires a different installed Recovery image')


def install(path, connection, *, expected_sha256=None, progress=lambda message: None,
            cancelled=lambda: False, output=None):
    """Update one freshly matched native connection, then verify NAND startup.

    Cancellation is honored before admission. Once accepted, finish observing
    the owned write and startup; stopping the host cannot cancel a NAND page.
    Neither a lost admission/reboot ACK nor a later timeout is replayed.
    """
    from tools.link.campaign import connect
    from tools.link.nano4_native_startup import wait_ready
    from tools.link.identity import decode
    from tools.link.nano4_link import begin_native_update, observe_native_update, storage_state
    from tools.link.session import AmbiguousCommand
    from tools.studio.installer import _save
    from tools.studio import nano4_setup_cache as cache
    package, data = load(path, expected_sha256=expected_sha256)
    if (connection.get('transport') != 'nano4-native' or connection.get('native_storage') is not True or
            not connection.get('port') or connection.get('identity', {}).get('target_id') != 'nano4g-n58s'):
        raise ValueError('Select the connected native storage Nano')
    if cancelled():
        raise RuntimeError('Native update cancelled before admission')
    root = Path(output) if output is not None else _scope()/secrets.token_hex(16)
    cache._guard(root)
    root.mkdir(parents=True, exist_ok=False)
    journal = root/'update.json'
    state = dict(format=TRANSACTION, phase='prepared',
        target_id='nano4g-n58s', package_sha256=package['sha256'], image=package['manifest'],
        installation_complete=False, automatic_mutation_replay=False)
    def save(phase, **values):
        state.update(phase=phase, **values)
        _save(journal, state, durable=True)
    save('prepared')
    session = None
    owner = ExitStack()
    installation_id = connection.get('native_installation_id')
    try:
        owner.enter_context(_update_owner(installation_id))
        progress('Checking native Nano storage and startup…')
        session, _, identity = connect(port=connection['port'], deadline_seconds=10)
        if any(identity[key] != connection['identity'][key] for key in
               ('target_id', 'image_kind', 'build_id', 'generation', 'image_sha256')):
            raise ValueError('Connected Nano software changed; refresh before updating')
        before = storage_state(session, identity)
        if before['installation_id'] != installation_id:
            raise ValueError('Selected Nano installation changed before update')
        # Startup confirmation can precede the final library/settings reads.
        # The installed normal-restart capability includes the firmware's
        # complete player/storage quiescence check; UPLOAD alone does not.
        # Wait before the durable admission boundary, sending only queries.
        idle_deadline=time.monotonic()+180
        waiting=False
        while identity['capabilities']&9!=9:
            if cancelled():
                save('cancelled-before-admission')
                raise RuntimeError('Native update cancelled before admission')
            if time.monotonic()>=idle_deadline:
                raise TimeoutError('Nano storage did not become idle before update; no upload was submitted')
            if not waiting:
                save('waiting-for-idle',previous_identity=identity,previous_storage=before)
                progress('Waiting for the Nano to finish its current storage work…')
                waiting=True
            time.sleep(.1)
            identity=decode(session.status())
            if any(identity[key]!=connection['identity'][key] for key in
                    ('target_id','image_kind','build_id','generation','image_sha256')):
                raise ValueError('Connected Nano software changed while waiting for update admission')
            before=storage_state(session,identity)
            if before['installation_id'] != installation_id:
                raise ValueError('Nano installation changed while waiting for update admission')
        require_matching_recovery(package, before)
        save('checked', previous_identity=identity, previous_storage=before,
             recovery_in_os_slot=package['recovery'])
        from tools.link.nano4_native_os import read_retained_faults
        previous_faults = read_retained_faults(session,identity)
        if previous_faults:save('checked',previous_device_diagnostics=previous_faults)
        if cancelled():
            save('cancelled-before-admission')
            raise RuntimeError('Native update cancelled before admission')
        # RAM transfer and persistent inactive-slot admission have separate boundaries.
        save('ram-staging', nand_admission_attempted=False)
        progress('Sending the native OS update. Keep USB connected…')
        upload_started=time.monotonic();upload_ui=upload_save=upload_started
        upload_saved_bytes=0
        def upload_progress(sent,total):
            nonlocal upload_ui,upload_save,upload_saved_bytes
            now=time.monotonic()
            if now-upload_ui>=1 or sent==total:
                progress(f'Sending native OS update: {sent*100//total}% '
                    f'({sent//1024:,} of {(total+1023)//1024:,} KiB). Keep USB connected…')
                upload_ui=now
            if now-upload_save>=10 or sent-upload_saved_bytes>=256*1024 or sent==total:
                # These ACKs concern volatile loader RAM, not durable media.
                # They provide progress evidence and never authorize resumption.
                state['ram_upload']=dict(acknowledged_bytes=sent,total_bytes=total,
                    elapsed_seconds=round(now-upload_started,3),volatile=True,
                    durable_media_prefix=False)
                _save(journal,state,durable=True)
                upload_save=now;upload_saved_bytes=sent
        from tools.studio.nano4_bulk_update import stage as stage_bulk
        def bulk_record(phase, **values):
            state.setdefault('bulk_upload',{}).update(phase=phase,**values)
            _save(journal,state,durable=True)
        session, staged = stage_bulk(session, identity, before, connection, data,
            progress=progress, transferred=upload_progress, record=bulk_record)
        accepted = begin_native_update(session, data, package['manifest']['sha256'],
            staged=staged, expected_root_sha256=before['root_sha256'],
            expected_installation_id=installation_id,
            before_admission=lambda: save('update-attempted', nand_admission_attempted=True))
        save('accepted', accepted=accepted)
        progress('Writing and verifying the inactive OS slot…')
        deadline = time.monotonic()+900
        while time.monotonic() < deadline:
            session,observed = observe_native_update(session,identity,port=connection['port'],deadline=deadline,
                expected=accepted,before=before,progress=progress,
                native_recovery_handler=lambda s,i,r:_hold_interrupted_recovery(s,i,r,
                    state=state,journal=journal,progress=progress))
            if state.get('observation') != observed:
                save('accepted', observation=observed)
            if observed['state'] == 3:
                faults = read_retained_faults(session,identity,expected_update=accepted)
                save('device-refused', observation=observed,device_failure=faults)
                raise RuntimeError('Native update stopped; inspect the saved transaction before recovery')
            if observed['state'] == 2:
                break
            if observed['state'] != 1:
                raise RuntimeError('Native update admission disappeared; inspect without repeating it')
            time.sleep(.1)
        else:
            raise TimeoutError('Native update did not finish; inspect its saved transaction without replay')
        _verify_fallback(before, observed['storage'])
        save('offered', observation=observed)
        refreshed = decode(session.hello())
        if not refreshed['capabilities'] & 8:
            raise RuntimeError('Native update is published but the device is not ready to restart')
        save('restart-attempted')
        progress('Restarting from the installed bootloader…')
        try:
            session.reboot('normal')
        except AmbiguousCommand as error:
            save('restart-ack-uncertain', detail=str(error))
        session.close(); session = None
        info = _image(data)
        ready = wait_ready(port=connection['port'], expected=info,
            generation=observed['storage']['boot_generation']+1,
            installation_id=before['installation_id'],recovery_build_id=before['recovery_build'],
            recovery_sha256=before['recovery_sha256'],progress=progress,
            observation=state.setdefault('startup_observation',{}),save=lambda:_save(journal,state,durable=True))
        if (not ready.get('native_storage', {}).get('startup_confirmed') or
                ready['native_storage'].get('installation_id')!=before['installation_id'] or
                ready['native_storage'].get('confirmed_slot')!=accepted['slot'] or
                ready['identity']['image_sha256'] != package['manifest']['sha256']):
            raise RuntimeError('New native OS startup was not independently confirmed')
        _verify_fallback(before, ready['native_storage'])
        save('complete', installation_complete=True, ready=ready)
        summary = 'Native Nano OS update and persistent startup verified.'
        return dict(passed=True, summary=summary, recovery_in_os_slot=recovery,
                    transaction=str(journal), ready=ready, hardware_qualified=False)
    except Exception as error:
        if state['phase'] not in ('device-refused', 'cancelled-before-admission'):
            save('inspection-required', failed_phase=state['phase'], detail=str(error),
                **(dict(diagnostics=error.diagnostics) if hasattr(error,'diagnostics') else {}))
        raise
    finally:
        try:
            if session is not None:
                session.close()
        finally:
            owner.close()
