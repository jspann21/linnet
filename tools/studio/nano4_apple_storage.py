"""Journal the explicit paired-Recovery Apple storage handoff.

This is a component of removal, not the Remove Linnet product action. CLOSED
ownership alone does not prove Apple-only startup or removal of private files.
"""
from pathlib import Path
from datetime import datetime, timezone
import secrets
import time

from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save

FORMAT = 'linnet-n58-apple-storage-transaction-v1'
IDENTITY = ('target_id', 'image_kind', 'profile', 'generation', 'build_id', 'image_sha256')


def _scope():
    return cache._scope().parent/'apple-storage'


def _check_installation(connection, installation_id):
    selected = connection.get('native_recovery_state') or {}
    if not installation_id or selected.get('installation_id') != installation_id:
        raise ValueError('Select the Nano installation for this Apple storage operation')


def _saved(path):
    from tools.studio.nano4_prebuilt import _json
    from tools.link.nano4_apple_storage import validate_request
    path = Path(path)
    cache._guard(path)
    if not path.resolve().is_relative_to(_scope().resolve()):
        raise ValueError('Apple storage receipt is outside its cache')
    state = _json(cache._read(path, 1024*1024))
    if (not isinstance(state, dict) or state.get('format') != FORMAT or
            state.get('automatic_mutation_replay') is not False or
            state.get('apple_only_restored') is not False or state.get('installation_removed') is not False or
            state.get('phase') not in ('checked', 'begin-attempted', 'accepted',
                'acknowledgement-uncertain', 'inspection-required', 'storage-closed') or
            state.get('storage_handoff_complete') != (state.get('phase') == 'storage-closed')):
        raise ValueError('Invalid saved Apple storage handoff')
    request = validate_request(bytes.fromhex(state['request']))
    identity = state.get('identity', {})
    if (request[112:144].hex() != identity.get('build_id') or
            request[48:80].hex() != path.parent.name or path.name != request[16:48].hex()+'.json'):
        raise ValueError('Saved Apple storage identity differs')
    return state


def _observe(state, journal, session, identity, *, progress, timeout):
    from tools.link import nano4_apple_storage as link
    if any(identity.get(k) != state['identity'].get(k) for k in IDENTITY):
        raise ValueError('Recovery changed; the accepted Apple storage operation cannot be repeated')
    request = bytes.fromhex(state['request'])
    deadline = time.monotonic()+timeout
    previous = None
    previous_phase = None
    from tools.studio.nano4_job_observation import SavedRecoveryObserver
    with SavedRecoveryObserver(session, state['port'], state['identity'], IDENTITY,
                               deadline=deadline, progress=progress) as observer:
        while time.monotonic() < deadline:
            observed = observer.read(lambda live: link.observe(live, identity, request=request))
            if observed != previous:
                state['observation'] = observed
                storage = observed['storage']
                phase = (observed['state'],) + tuple(
                    storage.get(k) for k in ('phase', 'error', 'source_epoch', 'root_generation'))
                if phase != previous_phase:
                    history = state.setdefault('phase_history', [])
                    history.append(dict(at=datetime.now(timezone.utc).isoformat(), state=observed['state'],
                        **{k:storage.get(k) for k in ('phase', 'error', 'source_epoch', 'root_generation',
                            'root_sha256', 'ownership', 'unsafe')}))
                    if len(history) > 128:
                        del history[1:-127]
                    previous_phase = phase
                _save(journal, state, durable=True)
                previous = observed
                progress('Preparing Apple storage: '+observed['state_name']+'. Keep USB connected.')
            if observed['state'] == 3:
                # Save the terminal state even if the diagnostic read is interrupted.
                try:
                    detailed = observer.read(lambda live: link.observe_failure(live, identity, request=request))
                    state['failure_detail'] = detailed.get('failure_detail')
                except (RuntimeError, OSError, ValueError) as error:
                    state['failure_detail_unavailable'] = str(error)
                _save(journal, state, durable=True)
                raise RuntimeError('Apple storage preparation stopped. Inspect the saved operation before continuing')
            if observed['state'] == 2:
                state.update(phase='storage-closed', storage_handoff_complete=True)
                _save(journal, state, durable=True)
                return dict(passed=True, transaction=str(journal), storage=observed['storage'],
                    apple_only_restored=False, installation_removed=False, hardware_qualified=False,
                    summary='Apple storage ownership verified. Apple-only startup and removal remain pending.')
            time.sleep(.25)
    raise TimeoutError('Apple storage is still owned by the accepted operation. Keep USB connected and inspect its receipt')


def prepare_storage(connection, *, progress=lambda message: None, cancelled=lambda: False,
                    receipt=lambda path: None):
    """Accept once; an uncertain ACK permits only a fresh read of that job."""
    from tools.link.campaign import connect
    from tools.link import nano4_apple_storage as link
    from tools.link.nano4_link import recovery_state
    from tools.link.session import AmbiguousCommand
    if (connection.get('transport') != 'nano4-native' or connection.get('native_recovery') is not True or
            not connection.get('port') or connection.get('identity', {}).get('image_kind') != 'boot'):
        raise ValueError('Select the paired Nano Recovery connection')
    if cancelled():
        raise RuntimeError('Apple storage preparation cancelled before admission')
    session = None
    state = journal = None
    try:
        session, _, identity = connect(port=connection['port'], deadline_seconds=10)
        if any(identity.get(k) != connection['identity'].get(k) for k in IDENTITY):
            raise ValueError('Nano Recovery changed before storage preparation')
        before = recovery_state(session, identity)
        _check_installation(connection, before['installation_id'])
        selected = connection['native_recovery_state']
        if (not selected.get('root_selected') or not before['root_selected'] or
                selected.get('root_sha256') != before['root_sha256']):
            raise ValueError('The Nano recovery Root changed before storage preparation')
        if link.observe(session, identity)['state'] != 0:
            raise ValueError('Inspect the existing Apple storage operation before starting another')
        request = link.prepare(identity, before, secrets.token_hex(32))
        folder = _scope()/before['installation_id']
        cache._guard(folder)
        folder.mkdir(parents=True, exist_ok=True)
        journal = folder/(request[16:48].hex()+'.json')
        if journal.exists():
            raise ValueError('Apple storage transaction already exists')
        state = dict(format=FORMAT, phase='checked', port=connection['port'], identity=identity,
            before=before, request=request.hex(), automatic_mutation_replay=False,
            storage_handoff_complete=False, apple_only_restored=False, installation_removed=False)
        _save(journal, state, durable=True)
        _saved(journal)
        receipt(str(journal))
        if cancelled():
            raise RuntimeError('Apple storage preparation cancelled before admission')
        state['phase'] = 'begin-attempted'
        _save(journal, state, durable=True)
        try:
            link.begin(session, request)
        except AmbiguousCommand as error:
            state.update(phase='acknowledgement-uncertain', detail=str(error))
            _save(journal, state, durable=True)
            session.close()
            session = None
            session, _, identity = connect(port=connection['port'], deadline_seconds=10)
        else:
            state['phase'] = 'accepted'
            _save(journal, state, durable=True)
        # Cancellation after acceptance does not interrupt or release a writer.
        return _observe(state, journal, session, identity, progress=progress, timeout=1800)
    except Exception as error:
        if state is not None and journal is not None:
            state.update(phase='inspection-required', detail=str(error), storage_handoff_complete=False)
            _save(journal, state, durable=True)
        raise
    finally:
        if session is not None:
            session.close()


def inspect_saved(path, connection, *, progress=lambda message: None):
    """Read the original live job. This path has no BEGIN or reboot call."""
    from tools.link.campaign import connect
    state = _saved(path)
    _check_installation(connection, Path(path).parent.name)
    if connection.get('port') != state['port'] or connection.get('native_recovery') is not True:
        raise ValueError('Select the same Nano Recovery port for this saved operation')
    session, _, identity = connect(port=state['port'], deadline_seconds=10)
    try:
        return _observe(state, Path(path), session, identity, progress=progress, timeout=1800)
    finally:
        session.close()
