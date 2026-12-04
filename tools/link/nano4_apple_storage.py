"""One-shot paired-Recovery storage handoff, distinct from Apple-only removal.

The caller must durably save the request before begin(). A saved request only
allows read-only observation of that exact live job, never automatic replay.
No DFU upload, boot-block restore, Apple entry or media deletion is performed.
"""
import struct
import zlib

from .nano4_link import decode_recovery_state
from .protocol import Command
from .session import AmbiguousCommand


def _digest(value):
    if (not isinstance(value, str) or len(value) != 64 or
            any(n not in '0123456789abcdef' for n in value) or value in ('0'*64, 'f'*64)):
        raise ValueError('Apple storage preparation requires an exact live identity')
    return bytes.fromhex(value)


def validate_request(request, *, magic=b'LNN4APS1'):
    if (not isinstance(request, bytes) or len(request) != 160 or
            request[:8] != magic or struct.unpack_from('<2I', request, 8) != (1, 160) or
            any(request[144:156]) or
            zlib.crc32(request[:156]) != struct.unpack_from('<I', request, 156)[0]):
        raise ValueError('Invalid Apple storage preparation request')
    for offset in (16, 48, 80, 112):
        _digest(request[offset:offset+32].hex())
    return request


def prepare(identity, storage, nonce):
    """Encode an exact request; no command is sent and no owner is acquired."""
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'boot' or
            identity.get('generation') != 0 or identity.get('healthy') or
            storage.get('active_recovery_build_id') != identity.get('build_id') or
            not storage.get('apple_storage_preparation_supported') or
            storage.get('phase') != 7 or storage.get('error') or storage.get('unsafe') or
            storage.get('ownership') != 3 or not storage.get('native_recovered') or
            not storage.get('mirrors_pristine') or storage.get('root_masks') != 0x707 or
            storage.get('attempt_pending') or storage.get('candidate_slot') != 255 or
            storage.get('confirmed_slot') not in (0, 1)):
        raise ValueError('Apple storage preparation needs idle paired Recovery with a confirmed native Root')
    raw = bytearray(b'LNN4APS1' + struct.pack('<2I', 1, 160) +
        _digest(nonce) + _digest(storage.get('installation_id')) +
        _digest(storage.get('root_sha256')) + _digest(identity.get('build_id')) + bytes(16))
    struct.pack_into('<I', raw, 156, zlib.crc32(raw[:156]))
    return validate_request(bytes(raw))


def begin(session, request):
    """Submit once, after the caller has saved its journal. Never retry here."""
    validate_request(request)
    if not getattr(session.transport, 'native_recovery', False):
        raise ValueError('Select the paired Nano Recovery connection')
    reply = session.request(Command.NANO4_APPLE_STORAGE_BEGIN, request)
    if reply != request:
        session.poisoned = True
        raise AmbiguousCommand('Apple storage preparation acknowledgement differs; inspect without repeating')


def decode_state(raw, identity, *, request=None, detail=False):
    if (not isinstance(raw, bytes) or len(raw) != 512 or raw[:8] != b'LNN4APO1' or
            struct.unpack_from('<I', raw, 12)[0] != 512 or any(raw[20:32]) or
            zlib.crc32(raw[:508]) != struct.unpack_from('<I', raw, 508)[0]):
        raise ValueError('Invalid Apple storage preparation observation')
    version, = struct.unpack_from('<I', raw, 8)
    if version not in (1, 2) or (version == 1 and any(raw[448:508])) or (
            version == 2 and (not detail or request is None)):
        raise ValueError('Unsupported Apple storage observation version')
    state, = struct.unpack_from('<I', raw, 16)
    if state > 3:
        raise ValueError('Unknown Apple storage preparation state')
    storage = decode_recovery_state(raw[192:448], identity)
    if not storage['apple_storage_preparation_supported']:
        raise ValueError('This Recovery does not support Apple storage preparation')
    accepted = raw[32:192]
    if state:
        validate_request(accepted)
        if (accepted[48:80].hex() != storage['installation_id'] or
                accepted[112:144].hex() != identity['build_id']):
            raise ValueError('Apple storage job belongs to a different installation or Recovery')
    elif any(accepted):
        raise ValueError('Unaccepted Apple storage job contains a request')
    if request is not None and (not state or accepted != validate_request(request)):
        raise ValueError('The saved Apple storage job is absent or different; do not repeat it')
    if state == 2 and (storage['phase'] != 7 or storage['error'] or storage['unsafe'] or
            storage['ownership'] != 1 or not storage['root_selected'] or
            not storage['mirrors_pristine'] or storage['root_masks'] != 0x707 or
            storage['attempt_pending'] or storage['candidate_slot'] != 255):
        raise ValueError('Apple storage handoff has no independently verified CLOSED Root')
    result = dict(state=state, state_name=('absent', 'running', 'closed', 'failed')[state],
        storage=storage, request=accepted.hex() if state else None,
        apple_only_restored=False, installation_removed=False, hardware_qualified=False)
    if version == 2:
        words = struct.unpack_from('<15I', raw, 448)
        if state != 3 or words[0] not in (0, 1) or (not words[0] and any(words)) or (
                words[0] and (words[1] > 64 or words[5] != storage['source_epoch'])):
            raise ValueError('Invalid Apple storage first-failure detail')
        result['failure_detail'] = dict(format='linnet-n58-apple-storage-fault-v1',
            available=bool(words[0]), words=list(words))
        if words[0]:
            result['failure_detail'].update(phase=words[1], gate=words[2], error=words[3],
                next=words[4], source_epoch=words[5], data_error=words[6], values=list(words[7:]))
    return result


def observe(session, identity, *, request=None):
    if not getattr(session.transport, 'native_recovery', False):
        raise ValueError('Select the paired Nano Recovery connection')
    return decode_state(session.request(Command.NANO4_APPLE_STORAGE_STATE), identity, request=request)


def observe_failure(session, identity, *, request):
    """Optional read-only detail; an older image may reject and poison Session.

    Call only after saving the original terminal failure, then close Session.
    The exact accepted request is an identity check, never a BEGIN replay.
    """
    if not getattr(session.transport, 'native_recovery', False):
        raise ValueError('Select the paired Nano Recovery connection')
    result = decode_state(session.request(Command.NANO4_APPLE_STORAGE_STATE, validate_request(request)),
        identity, request=request, detail=True)
    if result['state'] != 3 or 'failure_detail' not in result:
        raise ValueError('This Recovery has no terminal failure detail')
    return result
