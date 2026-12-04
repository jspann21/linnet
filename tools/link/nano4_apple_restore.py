"""Exact one-shot Apple boot restoration after the paired CLOSED-storage job."""
import struct
import zlib

from .nano4_apple_storage import _digest, validate_request as _request
from .nano4_link import decode_recovery_state
from .protocol import Command
from .session import AmbiguousCommand


def validate_request(request):
    return _request(request, magic=b'LNN4ARS1')


def prepare(identity, closed, nonce):
    storage = closed.get('storage', {})
    if (closed.get('state') != 2 or not storage.get('apple_boot_restoration_supported') or
            storage.get('active_recovery_build_id') != identity.get('build_id') or
            storage.get('phase') != 7 or storage.get('error') or storage.get('unsafe') or
            storage.get('ownership') != 1 or storage.get('root_masks') != 0x707 or
            not storage.get('mirrors_pristine') or storage.get('attempt_pending') or
            storage.get('candidate_slot') != 255 or storage.get('confirmed_slot') not in (0, 1)):
        raise ValueError('Apple boot restoration needs the exact completed native CLOSED-storage job')
    raw = bytearray(b'LNN4ARS1'+struct.pack('<2I', 1, 160)+_digest(nonce)+
        _digest(storage.get('installation_id'))+_digest(storage.get('root_sha256'))+
        _digest(identity.get('build_id'))+bytes(16))
    struct.pack_into('<I', raw, 156, zlib.crc32(raw[:156]))
    return validate_request(bytes(raw))


def begin(session, request):
    validate_request(request)
    if not getattr(session.transport, 'native_recovery', False):
        raise ValueError('Select the paired Nano Recovery connection')
    if session.request(Command.NANO4_APPLE_RESTORE_BEGIN, request) != request:
        session.poisoned = True
        raise AmbiguousCommand('Apple boot restoration acknowledgement differs; inspect without repeating')


def decode_state(raw, identity, *, request=None):
    if (not isinstance(raw, bytes) or len(raw) != 512 or raw[:8] != b'LNN4ARO1' or
            struct.unpack_from('<2I', raw, 8) != (1, 512) or any(raw[464:508]) or
            zlib.crc32(raw[:508]) != struct.unpack_from('<I', raw, 508)[0]):
        raise ValueError('Invalid Apple boot restoration observation')
    state, phase, error, verified = struct.unpack_from('<4I', raw, 16)
    physical, target, row, restart = struct.unpack_from('<4I', raw, 448)
    row_limit = 512 if state == 3 else 511 if phase == 1 else 127
    if state > 3 or phase > 10 or verified & ~15 or restart > 1 or target > 4 or row > row_limit:
        raise ValueError('Invalid Apple boot restoration state')
    before = decode_recovery_state(raw[192:448], identity)
    if not before['apple_boot_restoration_supported']:
        raise ValueError('This Recovery does not support Apple boot restoration')
    accepted = raw[32:192]
    if state:
        validate_request(accepted)
        if (accepted[48:80].hex() != before['installation_id'] or
                accepted[80:112].hex() != before['root_sha256'] or
                accepted[112:144].hex() != identity['build_id'] or
                before['ownership'] != 1 or before['root_masks'] != 0x707 or
                not before['mirrors_pristine'] or before['unsafe'] or before['error']):
            raise ValueError('Apple restoration belongs to a different CLOSED installation')
    elif any(accepted) or any((phase, error, verified, physical, target, row, restart)):
        raise ValueError('Unaccepted Apple restoration contains an active job')
    if request is not None and (not state or accepted != validate_request(request)):
        raise ValueError('The saved Apple restoration job is absent or different; do not repeat it')
    if state == 2 and (phase != 9 or error or verified != 15 or target != 4 or row or physical not in (4224, 4314)):
        raise ValueError('Apple boot restoration has no complete four-block verification')
    if restart and state != 2:
        raise ValueError('Incomplete Apple boot restoration cannot restart')
    return dict(state=state, state_name=('absent', 'running', 'boot-blocks-verified', 'failed')[state],
        phase=phase, error=error, verified_mask=verified, physical_bytes=physical, target=target, row=row,
        can_restart=bool(restart), request=accepted.hex() if state else None,
        before_closed_storage=before, apple_startup_verified=False, installation_removed=False,
        hardware_qualified=False)


def observe(session, identity, *, request=None):
    if not getattr(session.transport, 'native_recovery', False):
        raise ValueError('Select the paired Nano Recovery connection')
    return decode_state(session.request(Command.NANO4_APPLE_RESTORE_STATE), identity, request=request)
