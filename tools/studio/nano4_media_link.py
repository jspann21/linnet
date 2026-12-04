"""Media Manager discovery, live storage details, and Disk Mode handoff for Nano 4G Link."""
import time

from tools.link.identity import decode
from tools.link.nano4_link import (recovery_job_state, recovery_media_failure_diagnostics,
                                   recovery_state, storage_state)


def _native_disk_identity(session, identity):
    """Refresh transient disk availability after confirmed native startup."""
    if (identity['image_kind'] != 'os' or not identity['healthy'] or identity['capabilities'] & 32):
        return identity
    state = storage_state(session, identity)
    if (state['state'] != 1 or not state['startup_confirmed'] or state['attempt_pending'] or
            not state['native_write_candidate_ready'] or state['root_masks'] != 0x707):
        return identity
    fields = ('target_id', 'image_kind', 'profile', 'build_id', 'image_sha256', 'generation')
    deadline = time.monotonic() + 1
    while time.monotonic() < deadline:
        time.sleep(min(.1, max(0, deadline - time.monotonic())))
        current = decode(session.status())
        if any(current[key] != identity[key] for key in fields):
            raise ValueError('The Nano changed while checking disk availability')
        identity = current
        if identity['capabilities'] & 32:
            break
    return identity


def inspect_connection(session, port, identity):
    fields = dict(port=port['port'], transport=port['transport'],
                  native_storage=bool(port.get('native_storage')), native_recovery=bool(port.get('native_recovery')))
    if fields['native_recovery']:
        state = recovery_state(session, identity)
        fields['native_recovery_state'] = state
        details = recovery_media_failure_diagnostics(session, identity, state)
        if 'media_failure' in details:
            fields['native_media_failure'] = details['media_failure']
    elif fields['native_storage']:
        identity = _native_disk_identity(session, identity)
        if identity['capabilities'] & 32:
            live = storage_state(session, identity)
            if (not identity['healthy'] or not live['startup_confirmed'] or live['attempt_pending'] or
                    live['state'] != 1 or not live['native_write_candidate_ready']):
                raise ValueError('Nano Disk Mode requires a confirmed installation')
            installation = live['installation_id']
            if installation in ('0' * 64, 'f' * 64):
                raise ValueError('Nano installation identity is unavailable')
            fields.update(native_installation_id=installation, disk_serial=installation[:16].upper(),
                          recovery_sha256=live['recovery_sha256'])
    return identity, fields


def storage_details(session, identity, reconnect):
    from tools.link.music import command
    rows = []
    try:
        state = storage_state(session, identity)
    except (OSError, RuntimeError, ValueError):
        rows.append('Native storage details unavailable')
        session = reconnect()
    else:
        rows += ['Native storage  ' + state['state_name'].capitalize(),
                 'Startup  ' + ('Verified' if state['startup_confirmed'] else 'Checking')]
        if state['confirmed_slot'] in (0, 1):
            rows.append('Confirmed OS slot  ' + 'AB'[state['confirmed_slot']])
    try:
        library = command(session, identity, 'library-state')['state']
    except (OSError, RuntimeError, ValueError):
        reconnect()
    else:
        if library['phase'] == 3 and not library['error']:
            rows.append(f"Music library  {library['tracks']} tracks")
    return rows


def recovery_details(session, identity):
    job = recovery_job_state(session, identity)
    return ['Recovery  ' + job['state_name'].replace('-', ' ').capitalize(),
            'Hold switch  ' + ('Locked' if job['hold_locked'] else 'Unlocked'),
            'OS startup  Not yet confirmed']


def prepare_disk(session, current, connection, progress):
    from .nano4_native_media import prepare
    if not connection.get('native_storage') or not connection.get('native_installation_id'):
        raise ValueError('Connect the installed Nano in Linnet Link to open Disk Mode')
    installation = connection['native_installation_id']
    if connection.get('disk_serial') != installation[:16].upper():
        raise ValueError('The selected Nano installation changed. Choose Refresh before opening Disk Mode.')
    fields = ('target_id', 'profile', 'image_kind', 'build_id', 'image_sha256', 'generation')
    frozen = tuple(current[key] for key in fields)
    deadline = time.monotonic() + 30
    waiting = False
    while True:
        live = storage_state(session, current)
        if (live['installation_id'] != installation or not current['healthy'] or live['state'] != 1 or
                not live['startup_confirmed'] or live['attempt_pending'] or not live['native_write_candidate_ready']):
            raise ValueError('The native installation changed. Choose Refresh before opening Disk Mode.')
        if current['capabilities'] & 32:
            return current, prepare(current, live)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('Nano storage did not become idle before Disk Mode')
        if not waiting:
            progress('Waiting for your iPod to finish using storage…')
            waiting = True
        time.sleep(min(.1, remaining))
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('Nano storage did not become idle before Disk Mode')
        current = decode(session.status(timeout=min(5, remaining)))
        if tuple(current[key] for key in fields) != frozen:
            raise ValueError('The connected software changed while preparing Disk Mode.')
