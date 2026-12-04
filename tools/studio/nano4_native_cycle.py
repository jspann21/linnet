"""Controlled Windows entry to the installed Nano recovery kernel."""
import secrets
import time
from pathlib import Path

from tools.studio.installer import _save
from tools.studio import nano4_setup_cache as cache
from tools.studio.nano4_bringup import _quiet, _same


def _check_recovery_root(live, before):
    if live['root_selected'] and any(live[key] != before[key] for key in
            ('installation_id', 'root_sha256', 'recovery_sha256')):
        raise ValueError('Recovered installation differs from the requested recovery cycle')


def open_recovery(connection, *, progress=lambda message: None, cancelled=lambda: False, output=None):
    """Observe each installed reboot; select R before any automatic OS entry.

    A retry is possible only after independently observing a fresh healthy OS
    generation from the exact same installation. An uncertain reset ACK alone
    never authorizes replay. No image upload, claim or repair is submitted.
    """
    from tools.link.campaign import connect
    from tools.link.identity import decode
    from tools.link.nano4_link import storage_state, recovery_state, recovery_job_state, select_recovery
    from tools.link.session import AmbiguousCommand, DeviceError
    installation_id = connection.get('native_installation_id')
    if (connection.get('transport') != 'nano4-native' or connection.get('native_storage') is not True or
            not connection.get('port') or connection.get('identity', {}).get('image_kind') != 'os' or
            not installation_id):
        raise ValueError('Select the connected native storage Nano')
    if cancelled():
        raise RuntimeError('Opening recovery cancelled before restart')
    root = Path(output) if output is not None else cache._scope().parent/'native-cycles'/secrets.token_hex(16)
    cache._guard(root); root.mkdir(parents=True, exist_ok=False)
    journal = root/'recovery.json'
    state = dict(format='linnet-n58-installed-recovery-cycle-v1',phase='selected',complete=False,
        installation_complete=False,automatic_mutation_replay=False,reboots=[])
    def save(phase, **values):
        state.update(phase=phase, **values); _save(journal,state,durable=True)
    save('selected', installation_id=installation_id)
    session = None
    current_expected = connection['identity']
    try:
        for attempt in range(3):
            session, _, identity = connect(port=connection['port'],deadline_seconds=10)
            if not _same(identity,current_expected) or not identity['healthy']:
                raise ValueError('Nano startup changed before opening recovery')
            before = storage_state(session,identity)
            if (before['state']!=1 or not before['startup_confirmed'] or
                    not before['native_write_candidate_ready'] or before['attempt_pending'] or
                    before['installation_id']!=installation_id):
                raise ValueError('Native Nano startup is not confirmed for this recovery cycle')
            _quiet(session,identity)
            paired = before.get('paired_recovery_ready', False)
            capability = 16 if paired else 8
            idle_deadline = time.monotonic() + 180
            waiting = False
            while True:
                refreshed = decode(session.status())
                if not _same(identity, refreshed):
                    raise ValueError('Nano startup changed while waiting to open Recovery')
                if refreshed['capabilities'] & capability:
                    break
                if cancelled():
                    raise RuntimeError('Opening Recovery cancelled before restart')
                if time.monotonic() >= idle_deadline:
                    raise TimeoutError('Nano did not become idle before opening Recovery')
                if not waiting:
                    progress('Waiting for the Nano to finish its startup storage work...')
                    waiting = True
                time.sleep(.1)
            current = storage_state(session, refreshed)
            if any(current[key] != before[key] for key in ('installation_id', 'root_sha256', 'boot_generation',
                    'state', 'startup_confirmed', 'native_write_candidate_ready', 'attempt_pending', 'paired_recovery_ready')):
                raise ValueError('Nano storage changed before opening Recovery')
            state['reboots'].append(dict(identity=identity,storage=before,attempted=True))
            save('restart-attempted')
            progress('Opening the paired Recovery image...' if paired else
                     'Restarting into the installed Nano recovery image...')
            try:
                session.reboot('recovery' if paired else 'normal')
            except AmbiguousCommand as error:
                save('restart-ack-uncertain',detail=str(error))
            session.close();session=None
            deadline=time.monotonic()+600
            retry=False
            while time.monotonic()<deadline:
                try:
                    session,endpoint,observed=connect(port=connection['port'],deadline_seconds=2)
                except (OSError,ValueError,RuntimeError):
                    time.sleep(.1);continue
                if getattr(session.transport,'native_recovery',False):
                    initial=recovery_state(session,observed)
                    _check_recovery_root(initial, before)
                    if paired and not initial.get('active_recovery_build_id'):
                        raise RuntimeError('The paired Recovery did not start; the pinned loader is handling startup')
                    if (observed['image_kind']!='boot' or
                            initial['recovery_build_id'] not in ('0'*64,before['recovery_build']) or
                            (observed['build_id']!=before['recovery_build'] and
                             (not paired or initial.get('active_recovery_build_id')!=observed['build_id']))):
                        raise ValueError('Installed recovery image differs from its native Root binding')
                    if not initial['software_selection_supported']:
                        raise RuntimeError('This installed recovery image requires a newer native installation')
                    save('recovery-selection-attempted',recovery_identity=observed)
                    # Volatile selection is idempotent; no storage write, claim or
                    # staged-image lifetime is supplied by this request.
                    try:
                        select_recovery(session,observed)
                    except AmbiguousCommand:
                        session.close();session=None
                        session,_,again=connect(port=connection['port'],deadline_seconds=5)
                        if not _same(again,observed) or not getattr(session.transport,'native_recovery',False):
                            session.close();session=None;continue
                        selected=recovery_job_state(session,again)
                        _check_recovery_root(selected['storage'], before)
                        if selected['state']==0:
                            # No claim/staged image is possible without the latch.
                            # The idempotent volatile selector still performs its
                            # own before-entry check in the executing kernel.
                            try:select_recovery(session,again)
                            except DeviceError:
                                session.close();session=None;continue
                        elif selected['state']!=1:
                            raise RuntimeError('Recovery selection returned an unexpected owned job')
                    except DeviceError:
                        # Entry already started. Only a newly confirmed OS can
                        # authorize another complete restart below.
                        session.close();session=None;continue
                    progress('Recovering the installation for OS repair...')
                    while time.monotonic()<deadline:
                        job=recovery_job_state(session,observed);live=job['storage']
                        _check_recovery_root(live, before)
                        if live['unsafe'] or live['error'] or job['state']==6:
                            raise RuntimeError('Native recovery stopped; keep USB connected for inspection')
                        if (job['state']==1 and live['phase']==7 and live['root_selected'] and
                                live['mirrors_pristine'] and live['native_recovered'] and live['ownership']==3 and
                                not live['attempt_pending']):
                            if live['boot_generation'] != before['boot_generation']:
                                raise ValueError('Recovered boot generation differs from the requested recovery cycle')
                            result=dict(passed=True,summary='Nano recovery is ready. Choose Repair Nano OS to continue.',
                                transaction=str(journal),identity=observed,storage=live,physical_intervention=False,
                                installation_complete=False,hardware_qualified=False)
                            save('complete',complete=True,result=result)
                            return result
                        time.sleep(.05)
                    raise TimeoutError('Native recovery did not reach its independently recovered state')
                if getattr(session.transport,'native_storage',False) and observed['healthy']:
                    live=storage_state(session,observed)
                    if (observed['build_id']==identity['build_id'] and observed['image_sha256']==identity['image_sha256'] and
                            observed['generation']==before['boot_generation']+1 and live['startup_confirmed'] and
                            live['installation_id']==before['installation_id'] and
                            live['boot_generation']==before['boot_generation']+1 and
                            live['confirmed_slot']==before['confirmed_slot'] and
                            live['running_slot']==before['confirmed_slot'] and not live['attempt_pending']):
                        # A completed, independently confirmed startup is a new
                        # lifecycle boundary, rather than replay of an uncertain reset.
                        # An already confirmed slot adds ATTEMPT only; it does
                        # not need another candidate HEALTHY boot record.
                        save('OS-resumed-before-selection',observed_identity=observed,observed_storage=live)
                        current_expected=observed;retry=True;session.close();session=None;break
                session.close();session=None;time.sleep(.1)
            if not retry:
                raise TimeoutError('Nano recovery could not be observed after the controlled restart')
        raise RuntimeError('Nano resumed its OS before recovery selection; inspect the saved cycle')
    except Exception as error:
        save('inspection-required',failed_phase=state['phase'],error=str(error))
        raise
    finally:
        if session is not None:session.close()
