"""Journal one native Apple boot-block restoration after verified storage close.

Completion leaves the Nano in Recovery. A separately journaled normal restart,
Apple-volume binding, media verification and private-file cleanup are required
before the normal Remove Linnet action can report success.
"""
from pathlib import Path
import secrets
import time

from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save
from tools.studio.nano4_apple_storage import IDENTITY, _check_installation

FORMAT = 'linnet-n58-apple-boot-restoration-transaction-v1'


def _scope():
    return cache._scope().parent/'apple-restorations'


def _saved(path):
    from tools.studio.nano4_prebuilt import _json
    from tools.link.nano4_apple_restore import validate_request
    path = Path(path)
    cache._guard(path)
    if not path.resolve().is_relative_to(_scope().resolve()):
        raise ValueError('Apple restoration receipt is outside its cache')
    state = _json(cache._read(path, 1024*1024))
    if (not isinstance(state, dict) or state.get('format') != FORMAT or
            state.get('automatic_mutation_replay') is not False or
            state.get('apple_startup_verified') is not False or state.get('installation_removed') is not False or
            state.get('phase') not in ('checked', 'begin-attempted', 'accepted',
                'acknowledgement-uncertain', 'inspection-required', 'boot-blocks-verified') or
            state.get('boot_blocks_verified') != (state.get('phase') == 'boot-blocks-verified')):
        raise ValueError('Invalid saved Apple boot restoration')
    request = validate_request(bytes.fromhex(state['request']))
    identity = state.get('identity', {})
    if (request[112:144].hex() != identity.get('build_id') or
            request[48:80].hex() != path.parent.name or path.name != request[16:48].hex()+'.json'):
        raise ValueError('Saved Apple restoration identity differs')
    return state


def _observe(state, journal, session, identity, *, progress, timeout):
    from tools.link import nano4_apple_restore as link
    if any(identity.get(k) != state['identity'].get(k) for k in IDENTITY):
        raise ValueError('Recovery changed; the accepted Apple restoration cannot be repeated')
    request = bytes.fromhex(state['request'])
    deadline = time.monotonic()+timeout
    previous = None
    last_save = 0
    from tools.studio.nano4_job_observation import SavedRecoveryObserver
    with SavedRecoveryObserver(session, state['port'], state['identity'], IDENTITY,
                               deadline=deadline, progress=progress) as observer:
        while time.monotonic() < deadline:
            observed = observer.read(lambda live: link.observe(live, identity, request=request))
            stage = tuple(observed.get(k) for k in ('state', 'phase', 'target', 'verified_mask', 'error', 'can_restart'))
            now = time.monotonic()
            # NAND runs asynchronously. Row-by-row polling must not turn into a
            # synchronous host journal write for every programmed page.
            if stage != previous or now-last_save >= 5:
                state['observation'] = observed
                _save(journal, state, durable=True)
                previous, last_save = stage, now
                progress(f"Restoring Apple startup: {observed['state_name']}, block {min(observed['target']+1,4)} of 4. Keep USB connected.")
            if observed['state'] == 3:
                raise RuntimeError('Apple boot restoration stopped. Inspect the saved operation before continuing')
            if observed['state'] == 2:
                state.update(phase='boot-blocks-verified', boot_blocks_verified=True)
                _save(journal, state, durable=True)
                return dict(passed=True, transaction=str(journal), observation=observed,
                    apple_startup_verified=False, installation_removed=False, hardware_qualified=False,
                    summary='All four Apple boot blocks verified. Apple startup and Linnet file removal remain pending.')
            time.sleep(.25)
    raise TimeoutError('Apple restoration still owns the Nano. Keep USB connected and inspect the saved operation')


def restore_boot(storage_transaction, connection, *, progress=lambda message: None, cancelled=lambda: False,
                 receipt=lambda path: None):
    """Submit once after matching the SAME live completed storage job."""
    from tools.link.campaign import connect
    from tools.link import nano4_apple_restore as link, nano4_apple_storage as storage
    from tools.link.session import AmbiguousCommand
    from tools.studio.nano4_apple_storage import _saved as saved_storage
    previous = saved_storage(storage_transaction)
    _check_installation(connection, Path(storage_transaction).parent.name)
    if (previous['phase'] != 'storage-closed' or
            connection.get('transport') != 'nano4-native' or connection.get('native_recovery') is not True or
            connection.get('port') != previous['port']):
        raise ValueError('Select the same paired Recovery with its completed Apple storage job')
    if cancelled():
        raise RuntimeError('Apple restoration cancelled before admission')
    session = None
    state = journal = None
    try:
        session, _, identity = connect(port=connection['port'], deadline_seconds=10)
        if any(identity.get(k) != previous['identity'].get(k) for k in IDENTITY):
            raise ValueError('Recovery changed after Apple storage preparation')
        closed = storage.observe(session, identity, request=bytes.fromhex(previous['request']))
        if link.observe(session, identity)['state'] != 0:
            raise ValueError('Inspect the existing Apple restoration before starting another')
        request = link.prepare(identity, closed, secrets.token_hex(32))
        folder = _scope()/closed['storage']['installation_id']
        cache._guard(folder)
        folder.mkdir(parents=True, exist_ok=True)
        journal = folder/(request[16:48].hex()+'.json')
        if journal.exists():
            raise ValueError('Apple restoration transaction already exists')
        state = dict(format=FORMAT, phase='checked', port=connection['port'], identity=identity,
            closed_storage=closed, storage_transaction=str(Path(storage_transaction)), request=request.hex(),
            automatic_mutation_replay=False, boot_blocks_verified=False,
            apple_startup_verified=False, installation_removed=False)
        _save(journal, state, durable=True)
        _saved(journal)
        receipt(str(journal))
        if cancelled():
            raise RuntimeError('Apple restoration cancelled before admission')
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
        return _observe(state, journal, session, identity, progress=progress, timeout=1800)
    except Exception as error:
        if state is not None and journal is not None:
            state.update(phase='inspection-required', detail=str(error), boot_blocks_verified=False)
            _save(journal, state, durable=True)
        raise
    finally:
        if session is not None:
            session.close()


def inspect_saved(path, connection, *, progress=lambda message: None):
    """Inspect the original live job; no BEGIN, reboot or erase is replayed."""
    from tools.link.campaign import connect
    state = _saved(path)
    _check_installation(connection, Path(path).parent.name)
    if connection.get('port') != state['port'] or connection.get('native_recovery') is not True:
        raise ValueError('Select the same Nano Recovery port for the saved restoration')
    session, _, identity = connect(port=state['port'], deadline_seconds=10)
    try:
        return _observe(state, Path(path), session, identity, progress=progress, timeout=1800)
    finally:
        session.close()
