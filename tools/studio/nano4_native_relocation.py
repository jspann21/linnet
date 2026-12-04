"""One normal Link repair before Apple-only removal; journals never grant replay."""
import secrets
import struct
import time
from contextlib import ExitStack
from pathlib import Path


_MAP_OWNER = ('installation_id', 'recovery_sha256', 'running_generation',
              'root_sha256', 'root_generation', 'boot_generation', 'source_epoch')


def _same_map_owner(observed, pinned):
    if any(key not in observed or key not in pinned or observed[key] != pinned[key] for key in _MAP_OWNER):
        raise ValueError('The Nano recovery-map owner changed during verification')


def _confirmed(native, identity):
    if (native.get('state') != 1 or native.get('error') != 0 or native.get('root_masks') != 0x707 or
            native.get('startup_confirmed') is not True or native.get('attempt_pending') is not False or
            native.get('native_write_candidate_ready') is not True or
            native.get('running_generation') != identity['generation']):
        raise ValueError('Select the confirmed native Nano before recovery-map verification')


def _map_session(connection, expected, pinned, progress, *, quiet=False, timeout=300):
    """Return one open session and its complete map. Only a command 173 rejection can wait."""
    from tools.link.campaign import connect
    from tools.link.nano4_link import storage_state
    from tools.link.nano4_recovery_map import observe
    from tools.link.protocol import Command
    from tools.link.session import DeviceError
    from tools.studio.nano4_bringup import _quiet, _same

    deadline = time.monotonic() + timeout
    waiting = False
    while (remaining := deadline - time.monotonic()) > 0:
        with ExitStack() as opened:
            session, _, identity = connect(port=connection['port'], deadline_seconds=min(10, remaining))
            opened.callback(session.close)
            if not _same(identity, expected):
                raise ValueError('The running Nano changed before recovery-map verification')
            native = storage_state(session, identity)
            if native['installation_id'] != connection['native_installation_id']:
                raise ValueError('The selected Nano installation changed before recovery-map verification')
            if quiet and not waiting:
                _quiet(session, identity)
                native = storage_state(session, identity)
                if native['installation_id'] != connection['native_installation_id']:
                    raise ValueError('The Nano installation changed while stopping playback')
            _confirmed(native, identity)
            if pinned is None:
                pinned = native
            _same_map_owner(native, pinned)
            try:
                mapping = observe(session, identity)
            except DeviceError as error:
                if error.acknowledged_command != Command.NANO4_RECOVERY_MAP_STATE:
                    raise
            else:
                _same_map_owner(mapping, pinned)
                opened.pop_all()  # The caller now owns this session.
                return session, identity, native, mapping
        # Even an acknowledged rejection poisons the session. Recheck the
        # complete owner on a fresh connection before reading the map again.
        if not waiting:
            progress('Waiting for the Nano to finish checking the recovery-file map…')
            waiting = True
        time.sleep(min(1, max(0, deadline - time.monotonic())))
    raise TimeoutError('The Nano recovery-file map was still unavailable at the verification deadline')


def _read_ready(port, identity, before, *, pinned, library, timeout):
    from tools.link.campaign import wait_ready
    from tools.studio.nano4_bringup import _same

    image = dict(target_id=identity['target_id'], profile=identity['profile'],
                 build_id=identity['build_id'], sha256=identity['image_sha256'])
    ready = wait_ready(port=port, expected=image, generation=identity['generation'],
                       library=library, timeout=timeout)
    native = ready.get('native_storage', {})
    if (not _same(ready['identity'], identity) or
            any(native.get(key) != before[key] for key in ('installation_id', 'recovery_sha256', 'recovery_build'))):
        raise ValueError('The Nano changed while verifying recovery-file startup')
    _confirmed(native, identity)
    if pinned is not None:
        _same_map_owner(native, pinned)
    if library and (not isinstance(ready.get('library'), dict) or ready['library'].get('phase') != 3 or
                    ready['library'].get('error') != 0):
        raise ValueError('The Nano media library did not confirm readiness')
    return ready


def repair(connection, output, *, progress=lambda message: None, _resume=False):
    from tools.link.campaign import connect
    from tools.link.identity import decode
    from tools.link.nano4_relocation import observe
    from tools.link.protocol import Command
    from tools.link.session import AmbiguousCommand
    from tools.studio.installer import _save
    from tools.studio.nano4_bringup import _same
    from tools.studio.nano4_setup_cache import _guard, _read
    from tools.studio.nano4_prebuilt import _json

    installation_id = connection.get('native_installation_id')
    if not installation_id:
        raise ValueError('Select the installed Nano before preparing its recovery file')
    journal = Path(output)
    _guard(journal)
    if journal.exists() and not _resume:
        raise ValueError('Choose a fresh recovery-file repair receipt; inspect an interrupted job before retrying')
    if _resume:
        state = _json(_read(journal,1024*1024))
        if (state.get('format') != 'linnet-n58-recovery-file-repair-v1' or
                state.get('automatic_mutation_replay') is not False or
                type(state.get('complete')) is not bool or
                state.get('connection',{}).get('port') != connection.get('port') or
                state.get('connection',{}).get('native_installation_id') != installation_id or
                state.get('previous_storage',{}).get('installation_id') != installation_id):
            raise ValueError('Select the Nano installation and port for this saved recovery-file repair')
        if state['complete']:
            return verify_complete(connection,journal,progress=progress)
        before = state['previous_storage'];identity = state['previous_identity'];nonce = state['nonce']
        restarting = bool(state.get('restart_attempted') or state.get('startup_observation') or
                          state.get('phase') in ('restart-attempted','restart-acknowledgement-uncertain'))
        after_identity = dict(identity,generation=state.get('observation',{}).get('boot_generation',0)+1)
        request = struct.pack('<2I',1,identity['generation'])+bytes.fromhex(before['root_sha256']+nonce)
        if (state.get('request') != request.hex() or
                not (_same(identity,connection['identity']) or restarting and _same(after_identity,connection['identity'])) or
                len(bytes.fromhex(nonce)) != 32 or nonce in ('0'*64,'f'*64)):
            raise ValueError('The saved repair request differs from this running Nano')
        if 'continuation' in state and state['continuation'] != nonce+state['plan']['plan_sha256']:
            raise ValueError('The saved repair continuation differs from its sealed plan')
        if restarting:
            return _verify_restarted(connection,journal,state,progress=progress,observe_only=True)
        if state.get('detail'):
            state.setdefault('host_failures',[]).append(dict(phase=state['phase'],detail=state.pop('detail')))
    else:
        state = dict(format='linnet-n58-recovery-file-repair-v1', phase='checking', complete=False,
                     automatic_mutation_replay=False, connection=connection)
    session = None
    def save(phase=None, **values):
        if phase is not None:
            state['phase'] = phase
        state.update(values)
        _save(journal, state, durable=True)
    def fresh():
        nonlocal session
        if session is not None:
            session.close()
            session = None
        session, _, again = connect(port=connection['port'], deadline_seconds=10)
        if not _same(again, identity):
            raise ValueError('The running Nano changed during recovery-file repair')
        return again
    def read():
        try:
            return observe(session, identity)
        except AmbiguousCommand:
            fresh()
            return observe(session, identity)
    save()
    try:
        if _resume:
            session, _, identity = connect(port=connection['port'], deadline_seconds=10)
            if not _same(identity, connection['identity']):
                raise ValueError('The selected Nano changed before recovery-file inspection')
            save('observing-retained-job',observation_resumed=True)
            progress('Checking the Nano’s retained recovery-file job. Preparation has not been repeated…')
        else:
            session, identity, before, mapping = _map_session(
                connection, connection['identity'], None, progress, quiet=True)
            save(previous_identity=identity, previous_storage=before, previous_map=mapping)
            needed = (mapping['first_original_matches'] != 1 or
                      len(mapping['observed_logical_groups']) != 1 or
                      bool(mapping['outside_first_reservation']) or bool(mapping['invalid_data_tags']))
            if not needed:
                save('complete', complete=True, repaired=False)
                return dict(passed=True, repaired=False, connection=connection, transaction=str(journal))
            live = observe(session, identity)
            if live['installation_id'] != installation_id or live['root_sha256'] != before['root_sha256']:
                raise ValueError('The Nano installation changed before preparing its recovery file')
            if live['state']:
                raise RuntimeError('Nano recovery-file repair already has a retained job; inspect it before preparing another')
            nonce = secrets.token_hex(32)
            request = struct.pack('<2I', 1, identity['generation'])+bytes.fromhex(before['root_sha256']+nonce)
            save('prepare-attempted', request=request.hex(), nonce=nonce)
            progress('Preparing the Nano recovery file for Apple restoration…')
            try:
                ack = session.request(Command.NANO4_RELOCATION_PREPARE, request, timeout=60)
                if ack != request:
                    session.poisoned = True
                    raise AmbiguousCommand('Recovery-file preparation acknowledgement differs')
            except AmbiguousCommand as error:
                save('prepare-acknowledgement-uncertain', detail=str(error))
                fresh()
        deadline = time.monotonic()+3600
        continued = 'continuation' in state
        last = None
        while time.monotonic() < deadline:
            live = read()
            if (live['installation_id'] != before['installation_id'] or live['nonce'] != nonce or
                    live['initial_root_sha256'] != before['root_sha256'] or
                    (live.get('native_context_available',True) and
                     live['recovery_sha256'] != before['recovery_sha256']) or not live['state']):
                raise ValueError('Nano recovery-file job differs from its durable request')
            signature = (live['state'], live['phase'], live['error'], live['source_epoch'], live['verified_bytes'],
                         live.get('native_context_available',True),live['root_sha256'],live['boot_generation'])
            if signature != last:
                save(observation=live)
                messages = {1:'Finishing native storage changes…', 2:'Checking the protected Nano system files…',
                            3:'Verifying recovery-file placement…', 4:'Planning a durable recovery-file move…',
                            5:'Saving the verified recovery-file plan…', 6:'Copying and verifying the recovery file…',
                            7:'Independently checking the copied recovery file…', 8:'Publishing the recovery-file directory change…',
                            9:'Finishing recovery-file storage changes…', 10:'Checking the recovery file after storage maintenance…',
                            11:'Verifying the new recovery-file map…', 12:'Rechecking the complete storage namespace…',
                            13:'Publishing the verified recovery-file map…', 14:'Verifying the new recovery records…',
                            15:'Recovery-file repair verified. Preparing restart…',
                            17:'Reclaiming space for verified recovery records…', 18:'Preparing native storage after recovery maintenance…',
                            19:'Refreshing corrected storage metadata…', 20:'Independently verifying refreshed storage metadata…'}
                progress(messages.get(live['phase'], 'Checking Nano recovery-file repair…')
                         if live.get('native_context_available',True) else
                         'Reconstructing the native storage records for the accepted repair…')
                last = signature
            if live['state'] == 5 or live['unsafe'] or live['error']:
                raise RuntimeError('Nano recovery-file repair stopped in phase '+str(live['phase'])+
                                   ' (error '+str(live['error'])+'). Keep USB connected for inspection.')
            if not live.get('native_context_available',True):
                time.sleep(.2)
                continue
            if live['state'] == 2:
                if continued:
                    raise RuntimeError('Recovery-file continuation has no verified acceptance; inspect the saved job')
                payload = bytes.fromhex(nonce+live['plan_sha256'])
                # This durable record precedes the FIRST payload write. The
                # device revalidates the exact sealed plan and every before
                # image; host coordinates never grant a write destination.
                save('continuation-attempted', plan=live, continuation=payload.hex())
                continued = True
                try:
                    ack = session.request(Command.NANO4_RELOCATION_CONTINUE, payload, timeout=20)
                    if ack != payload:
                        session.poisoned = True
                        raise AmbiguousCommand('Recovery-file continuation acknowledgement differs')
                except AmbiguousCommand as error:
                    save('continuation-acknowledgement-uncertain', detail=str(error))
                    fresh()
            elif live['state'] == 4:
                break
            time.sleep(.2)
        else:
            raise TimeoutError('Nano recovery-file repair is still pending. Inspect the saved job; it has not been repeated.')
        save('repair-verified', observation=live)
        status = decode(session.status())
        if not _same(status, identity) or not status['capabilities'] & 8:
            raise RuntimeError('The verified recovery-file repair is not ready for a normal restart')
        save('restart-attempted',restart_attempted=True)
        progress('Restarting Linnet with the verified recovery file…')
        try:
            session.reboot('normal')
        except AmbiguousCommand as error:
            save('restart-acknowledgement-uncertain', detail=str(error))
        session.close()
        session = None
        return _verify_restarted(connection,journal,state,progress=progress)
    except Exception as error:
        evidence = {'raw_observation':error.observation_hex} if hasattr(error,'observation_hex') else {}
        save('inspection-required', detail=str(error), complete=False,**evidence)
        raise
    finally:
        if session is not None:
            session.close()


def resume(connection, output, *, progress=lambda message: None):
    """Observe the saved job/startup; never replay Prepare, continuation or reset."""
    return repair(connection,output,progress=progress,_resume=True)


def _verify_restarted(connection, journal, state, *, progress, observe_only=False):
    from tools.link.nano4_native_startup import wait_ready
    from tools.studio.nano4_bringup import _same
    from tools.studio.nano4_native_remove import _native
    from tools.studio.installer import _save
    identity=state['previous_identity'];before=state['previous_storage'];live=state.get('observation',{})
    if (live.get('state')!=4 or live.get('phase')!=15 or live.get('error') or live.get('unsafe') or
            not live.get('native_context_available',True) or
            live.get('installation_id')!=before['installation_id'] or
            live.get('initial_root_sha256')!=before['root_sha256'] or live.get('nonce')!=state['nonce'] or
            live.get('recovery_sha256')!=before['recovery_sha256'] or
            live.get('root_sha256')!=live.get('result_root_sha256') or
            live.get('map_sha256') in (None,'0'*64,'f'*64)):
        raise ValueError('The saved restart has no fully verified recovery-file publication')
    def save(phase=None,**values):
        if phase is not None:state['phase']=phase
        state.update(values);_save(journal,state,durable=True)
    try:
        save('observing-restarted-repair',restart_attempted=True)
        port = connection['port']
        restarted = dict(identity, generation=live['boot_generation'] + 1)
        startup = state.setdefault('startup_observation', {})
        if observe_only:
            pinned = None
            if startup.get('phase') == 'confirmed':
                if not _same(startup['identity'], restarted):
                    raise ValueError('The saved confirmed startup differs from the repaired Nano')
                pinned = startup['native_storage']
            ready = _read_ready(port, restarted, before, pinned=pinned, library=False, timeout=600)
            startup.update(phase='confirmed', identity=ready['identity'], native_storage=ready['native_storage'])
            save()
        else:
            image = dict(target_id=identity['target_id'], profile=identity['profile'],
                         build_id=identity['build_id'], sha256=identity['image_sha256'])
            ready = wait_ready(port=port, expected=image, generation=restarted['generation'],
                installation_id=before['installation_id'], recovery_build_id=before['recovery_build'],
                recovery_sha256=before['recovery_sha256'], progress=progress,
                observation=startup, save=lambda:save())
        current=_native(before['installation_id'],False,progress,timeout=60)
        if (current['port'] != port or not _same(current['identity'], restarted) or
                not _same(ready['identity'], restarted)):
            raise ValueError('The Nano startup changed after recovery-file verification')
        session, _, _, after = _map_session(current, restarted, ready['native_storage'], progress)
        session.close()
        if (after['installation_id']!=before['installation_id'] or after['map_sha256']!=live['map_sha256'] or
                after['first_original_matches']!=1 or len(after['observed_logical_groups'])!=1 or
                after['outside_first_reservation'] or after['invalid_data_tags']):
            raise RuntimeError('The repaired Nano recovery map did not persist through normal startup')
        ready = _read_ready(port, restarted, before, pinned=after, library=True, timeout=60)
        state.pop('detail',None)
        save('complete',complete=True,repaired=True,ready=ready,final_map=after,connection=current)
        return dict(passed=True,repaired=True,connection=current,transaction=str(journal),ready=ready)
    except Exception as error:
        save('inspection-required',complete=False,detail=str(error))
        raise


def verify_complete(connection, output, *, progress=lambda message: None):
    """Recheck a terminal repair after a host interruption, using reads only."""
    from tools.studio.nano4_bringup import _same
    from tools.studio.nano4_setup_cache import _guard, _read
    from tools.studio.nano4_prebuilt import _json

    journal = Path(output)
    _guard(journal)
    saved = _json(_read(journal, 1024*1024))
    if (saved.get('format') != 'linnet-n58-recovery-file-repair-v1' or
            saved.get('automatic_mutation_replay') is not False or saved.get('phase') != 'complete' or
            saved.get('complete') is not True or type(saved.get('repaired')) is not bool):
        raise ValueError('The saved recovery-file job needs inspection; it has not been repeated')
    before = saved['previous_storage']
    expected = saved['ready']['identity'] if saved['repaired'] else saved['previous_identity']
    mapping = saved['final_map'] if saved['repaired'] else saved['previous_map']
    if (connection.get('port') != saved['connection']['port'] or not _same(connection['identity'], expected) or
            connection.get('native_installation_id') != before['installation_id'] or
            saved['connection'].get('native_installation_id') != before['installation_id']):
        raise ValueError('The selected Nano differs from the completed recovery-file repair')
    port = connection['port']
    session, _, _, current = _map_session(connection, expected, mapping, progress)
    session.close()
    if (current['map_sha256'] != mapping['map_sha256'] or
            current['installation_id'] != before['installation_id'] or
            current['recovery_sha256'] != before['recovery_sha256'] or
            current['first_original_matches'] != 1 or len(current['observed_logical_groups']) != 1 or
            current['outside_first_reservation'] or current['invalid_data_tags']):
        raise ValueError('The completed recovery-file map no longer matches the live Nano')
    ready = _read_ready(port, expected, before, pinned=current, library=True, timeout=60)
    progress('The completed recovery-file repair and current startup are verified.')
    return dict(passed=True,repaired=saved['repaired'],connection=connection,transaction=str(journal),ready=ready)
