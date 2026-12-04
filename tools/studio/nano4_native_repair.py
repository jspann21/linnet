"""Saved Windows repair of a Root-aware Nano installation through recovery Link."""
import secrets
import time
from pathlib import Path

from tools.studio import nano4_native_update as update
from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save

FORMAT = 'linnet-n58-native-repair-transaction-v1'
IDENTITY_FIELDS = ('target_id', 'image_kind', 'profile', 'build_id', 'generation', 'image_sha256')


def _scope():
    return cache._scope().parent/'native-repairs'


def _digest(value):
    return (isinstance(value, str) and len(value) == 64 and
            all(c in '0123456789abcdef' for c in value) and value not in ('0'*64, 'f'*64))


def _saved(path):
    from tools.studio.nano4_prebuilt import _json
    path = Path(path)
    cache._guard(path)
    state = _json(cache._read(path, 1024*1024))
    if (not isinstance(state, dict) or state.get('format') != FORMAT or
            state.get('target_id') != 'nano4g-n58s' or
            state.get('automatic_mutation_replay') is not False or
            type(state.get('installation_complete')) is not bool or
            state.get('phase') not in ('checked', 'cancelled-before-admission', 'claim-attempted',
                'install-attempted', 'accepted', 'waiting-for-hold', 'restart-attempted',
                'restart-ack-uncertain', 'inspection-required', 'complete') or
            state['installation_complete'] != (state['phase'] == 'complete')):
        raise ValueError('Invalid saved Nano repair')
    image, before, identity = (state.get(key, {}) for key in
        ('image', 'previous_storage', 'previous_identity'))
    if (not all(isinstance(value, dict) for value in (image, before, identity)) or
            not update._manifest_profile(image) or image.get('format') != update.FORMAT or
            image.get('target_id') != 'nano4g-n58s' or image.get('development_only') is not True or
            image.get('hardware_qualified') is not False or image.get('ordinary_installation') is not False or
            type(image.get('bytes')) is not int or not 192 <= image['bytes'] <= 0x400000 or
            not all(_digest(value) for value in (image.get('sha256'), image.get('build_id'),
                state.get('package_sha256'), before.get('installation_id'), before.get('root_sha256'))) or
            type(before.get('boot_generation')) is not int or not 0 <= before['boot_generation'] < 0xfffffffd or
            type(before.get('confirmed_slot')) is not int or before['confirmed_slot'] not in (0, 1, 255) or
            identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'boot' or
            identity.get('profile') != 'release' or type(identity.get('generation')) is not int or
            identity['generation'] != 0 or
            not _digest(identity.get('build_id')) or identity.get('image_sha256') != '0'*64 or
            before.get('active_recovery_build_id',before.get('recovery_build_id')) != identity['build_id'] or
            not _digest(before.get('recovery_sha256'))):
        raise ValueError('Saved Nano repair lacks its exact image and installation binding')
    return state


def pending():
    root = _scope()
    cache._guard(root)
    found = []
    for path in root.glob('*/repair.json'):
        try:
            state = _saved(path)
            if state['installation_complete'] or state.get('phase') in ('checked', 'cancelled-before-admission'):
                continue
            found.append(dict(transaction=str(path), label='Nano repair · '+state['image']['build_id'][:12],
                installation_id=state['previous_storage']['installation_id'], modified=path.stat().st_mtime_ns))
        except (OSError, ValueError, TypeError):
            continue
    return sorted(found, key=lambda item: item['modified'], reverse=True)


def _expected(state):
    before, image = state['previous_storage'], state['image']
    slot = before['confirmed_slot'] ^ 1 if before['confirmed_slot'] < 2 else 0
    return dict(slot=slot, bytes=image['bytes'], build_id=image['build_id'], image_sha256=image['sha256'],
        root_sha256=before['root_sha256'], installation_id=before['installation_id'])


def _complete(state, journal, ready):
    before, image = state['previous_storage'], state['image']
    identity, native = ready.get('identity', {}), ready.get('native_storage', {})
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'os' or
            identity.get('profile') != update._manifest_profile(image) or not identity.get('healthy') or
            identity.get('build_id') != image['build_id'] or identity.get('image_sha256') != image['sha256'] or
            identity.get('generation') != before['boot_generation']+2 or
            native.get('state') != 1 or not native.get('startup_confirmed') or
            not native.get('native_write_candidate_ready') or
            native.get('installation_id') != before['installation_id'] or
            native.get('confirmed_slot') != _expected(state)['slot']):
        raise RuntimeError('Repaired Nano startup has not been independently confirmed')
    completed = dict(state, phase='complete', installation_complete=True, ready=ready)
    _save(journal, completed, durable=True)
    state.update(completed)
    return dict(passed=True, summary='Nano repair and persistent startup verified.',
        transaction=str(journal), ready=ready, hardware_qualified=False)


def _finish(state, journal, session, identity, port, progress, startup_wait=None):
    from tools.link.nano4_native_startup import wait_ready
    from tools.link.identity import decode
    from tools.link.nano4_link import observe_recovery
    from tools.link.session import AmbiguousCommand
    try:
        expected = _expected(state)
        started = time.monotonic()
        deadline = started+900
        reported = started-5
        prompted = False
        while time.monotonic() < deadline:
            session,observed = observe_recovery(session,identity,port=port,deadline=deadline,expected=expected,progress=progress)
            if observed['storage']['installation_id'] != expected['installation_id']:
                raise ValueError('Connected Nano installation changed during repair')
            now = time.monotonic()
            if observed!=state.get('observation'):
                state['observation']=observed
                state['observation_elapsed_seconds']=round(now-started,3)
                _save(journal,state,durable=True)
            if observed['state'] == 6:
                from tools.link.nano4_native_os import read_retained_faults
                faults = read_retained_faults(session,identity,expected_update=expected)
                if faults:
                    state['device_failure']=faults
                    _save(journal,state,durable=True)
                raise RuntimeError('Nano repair stopped; inspect the saved transaction before continuing')
            if observed['state'] == 5:
                if observed['storage']['boot_generation'] != state['previous_storage']['boot_generation']+1:
                    raise ValueError('Repaired Nano has an unexpected Boot generation')
                if observed['can_restart']:
                    break
                if not prompted:
                    state.update(phase='waiting-for-hold', observation=observed)
                    _save(journal, state, durable=True)
                    progress('The repaired OS is verified. Unlock the Nano’s Hold switch to restart. Keep USB connected.')
                    prompted = True
            elif observed['state'] != 4:
                state.update(phase='inspection-required', observation=observed)
                _save(journal, state, durable=True)
                return dict(passed=False, summary='This repair has no verified OS offer. It has not been repeated. '
                    'Keep USB connected and inspect recovery.', transaction=str(journal), hardware_qualified=False)
            elif now-reported >= 5:
                seconds = int(now-started)
                elapsed = f'{seconds//60} min {seconds%60:02d} sec' if seconds>=60 else f'{seconds} sec'
                step = {42:'Writing and checking Nano software',
                        41:'Saving Nano startup settings'}.get(observed['storage']['phase'],
                                                              'Preparing Nano storage')
                progress(f'{step}… {elapsed} elapsed. Keep USB connected.')
                reported = now
            time.sleep(.1)
        else:
            raise TimeoutError('Nano repair is not ready to restart. Keep USB connected and check the saved repair.')
        refreshed = decode(session.hello())
        if any(refreshed[key] != identity[key] for key in IDENTITY_FIELDS) or not refreshed['capabilities'] & 8:
            raise ValueError('Nano recovery changed or is not ready for installed startup')
        state.update(phase='restart-attempted', observation=observed)
        _save(journal, state, durable=True)
        progress('Restarting the repaired OS from the installed bootloader…')
        try:
            session.reboot('normal')
        except AmbiguousCommand as error:
            state.update(phase='restart-ack-uncertain', detail=str(error))
            _save(journal, state, durable=True)
        session.close()
        kwargs=dict(port=port, expected=dict(target_id='nano4g-n58s', profile=update._manifest_profile(state['image']),
            build_id=state['image']['build_id'], sha256=state['image']['sha256'],startup_diagnostics=True),
            generation=state['previous_storage']['boot_generation']+2, timeout=600)
        if startup_wait is None:
            before=state['previous_storage']
            kwargs.update(timeout=1800,installation_id=before['installation_id'],
                recovery_build_id=before['recovery_build_id'],recovery_sha256=before['recovery_sha256'],
                progress=progress,observation=state.setdefault('startup_observation',{}),
                save=lambda:_save(journal,state,durable=True))
        ready = (startup_wait or wait_ready)(**kwargs)
        return _complete(state, journal, ready)
    finally:
        session.close()


def _install(path, connection, *, expected_sha256=None, progress=lambda message: None,
             cancelled=lambda: False, output, startup_wait=None):
    """Claim once, write the other slot once, and independently confirm startup.

    Every uncertain mutation is saved before submission. Reconnection inspects
    the original job; it never repeats a claim, upload or install command.
    """
    from tools.link.campaign import connect
    from tools.link.nano4_link import recovery_job_state, observe_recovery, claim_recovery, begin_recovery_install
    package, data = update.load(path, expected_sha256=expected_sha256)
    if (connection.get('transport') != 'nano4-native' or connection.get('native_recovery') is not True or
            not connection.get('port') or connection.get('identity', {}).get('image_kind') != 'boot'):
        raise ValueError('Select the connected Nano recovery image')
    if cancelled():
        raise RuntimeError('Nano repair cancelled before admission')
    root = Path(output)
    journal = root/'repair.json'
    state = dict(format=FORMAT, target_id='nano4g-n58s', phase='prepared',
        package_sha256=package['sha256'], image=package['manifest'],
        automatic_mutation_replay=False, installation_complete=False)
    session = None
    try:
        progress('Checking the connected Nano recovery image…')
        session, _, identity = connect(port=connection['port'], deadline_seconds=10)
        if any(identity[key] != connection['identity'][key] for key in IDENTITY_FIELDS):
            raise ValueError('Nano recovery changed. Refresh before repairing')
        job = recovery_job_state(session, identity)
        before = job['storage']
        selected = connection.get('native_recovery_state') or {}
        if (not selected.get('root_selected') or not before.get('root_selected') or
                selected.get('installation_id') != before['installation_id'] or
                selected.get('root_sha256') != before['root_sha256']):
            raise ValueError('The selected Nano installation changed. Refresh before repairing.')
        update.require_matching_recovery(package, before)
        state.update(phase='checked', previous_identity=identity, previous_storage=before)
        from tools.link.nano4_native_os import read_retained_faults
        previous_faults = read_retained_faults(session,identity)
        if previous_faults:state['previous_device_diagnostics']=previous_faults
        _save(journal, state, durable=True)
        _saved(journal)
        if cancelled():
            state['phase'] = 'cancelled-before-admission'
            _save(journal, state, durable=True)
            raise RuntimeError('Nano repair cancelled before admission')
        # The full expected image is durable even if either command ACK is lost.
        state.update(phase='claim-attempted', expected=_expected(state))
        _save(journal, state, durable=True)
        claim_recovery(session, expected_root_sha256=before['root_sha256'],
            expected_installation_id=before['installation_id'])
        progress('Preparing native storage for the replacement OS…')
        deadline = time.monotonic()+900
        while time.monotonic() < deadline:
            session,job = observe_recovery(session,identity,port=connection['port'],deadline=deadline,progress=progress)
            if (job['claimed_root_sha256'] != before['root_sha256'] or
                    job['storage']['installation_id'] != before['installation_id']):
                raise ValueError('Nano recovery ownership changed during preparation')
            if job['state'] == 3:
                break
            if job['state'] != 2:
                raise RuntimeError('Nano recovery could not prepare the OS slot')
            time.sleep(.1)
        else:
            raise TimeoutError('Nano recovery preparation did not finish')
        state['phase'] = 'install-attempted'
        _save(journal, state, durable=True)
        progress('Transferring the replacement OS to the Nano. Keep USB connected…')
        reported_percent = -5
        def transferred(done, total):
            nonlocal reported_percent
            percent = done*100//total
            if percent >= reported_percent+5 or percent == 100:
                reported_percent = percent
                progress(f'Transferring the replacement OS: {percent}%')
        accepted = begin_recovery_install(session, data, package['manifest']['sha256'],
            expected_root_sha256=before['root_sha256'], expected_installation_id=before['installation_id'],
            progress=transferred)
        progress('Writing and verifying the replacement OS. Keep USB connected…')
        if any(accepted[key] != value for key, value in _expected(state).items()):
            raise ValueError('Nano repair admission differs from the saved selection')
        state.update(phase='accepted', accepted=accepted)
        _save(journal, state, durable=True)
        return _finish(state, journal, session, identity, connection['port'], progress, startup_wait=startup_wait)
    except Exception as error:
        if state['phase'] not in ('prepared', 'checked', 'cancelled-before-admission', 'complete'):
            if hasattr(error,'diagnostics'):
                fault=journal.with_name('startup-fault.json')
                _save(fault,error.diagnostics,durable=True)
                state['startup_fault']=str(fault)
            state.update(failed_phase=state['phase'], phase='inspection-required', detail=str(error))
            _save(journal, state, durable=True)
        raise
    finally:
        if session is not None:
            session.close()


def _resume(path, connection, *, progress=lambda message: None, cancelled=lambda: False):
    """Inspect one saved job; finish only its exact live offer or healthy OS."""
    from tools.link.campaign import connect
    from tools.link.nano4_link import storage_state
    journal = Path(path)
    state = _saved(journal)
    if (state['installation_complete'] or connection.get('transport') != 'nano4-native' or
            not connection.get('port')):
        raise ValueError('Select an interrupted repair and its connected Nano')
    selected = (connection.get('native_installation_id') if connection.get('native_storage') else
                (connection.get('native_recovery_state') or {}).get('installation_id'))
    if selected != state['previous_storage']['installation_id']:
        raise ValueError('This saved repair belongs to a different Nano installation')
    if cancelled():
        raise RuntimeError('Saved Nano repair check cancelled')
    session = None
    try:
        progress('Checking the saved repair against the connected installation…')
        session, _, identity = connect(port=connection['port'], deadline_seconds=10)
        if getattr(session.transport, 'native_storage', False):
            native = storage_state(session, identity)
            return _complete(state, journal, dict(ready=True, identity=identity, native_storage=native))
        if (not getattr(session.transport, 'native_recovery', False) or
                any(identity[key] != state['previous_identity'][key] for key in IDENTITY_FIELDS)):
            raise ValueError('Connected recovery differs from this saved repair')
        return _finish(state, journal, session, identity, connection['port'], progress)
    except Exception as error:
        state.update(failed_phase=state['phase'], phase='inspection-required', detail=str(error))
        _save(journal, state, durable=True)
        raise
    finally:
        if session is not None:
            session.close()


def install(path, connection, *, expected_sha256=None, progress=lambda message: None,
            cancelled=lambda: False, output=None, startup_wait=None):
    root = Path(output) if output is not None else _scope()/secrets.token_hex(16)
    cache._guard(root)
    root.mkdir(parents=True, exist_ok=False)
    with cache._exclusive(root):
        return _install(path, connection, expected_sha256=expected_sha256, progress=progress,
            cancelled=cancelled, output=root, startup_wait=startup_wait)


def resume(path, connection, *, progress=lambda message: None, cancelled=lambda: False):
    journal = Path(path)
    cache._guard(journal)
    with cache._exclusive(journal.parent):
        return _resume(journal, connection, progress=progress, cancelled=cancelled)
