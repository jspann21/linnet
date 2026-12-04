"""Stage one complete native NAND group and follow its single commit to completion."""
import hashlib
import os
import secrets
import struct
import time
import zlib

from tools.link.nano4_media import begin_request

SIZE = 2097152
CHUNK = 65504


def cdb(opcode, size, checksum=0):
    return bytes((opcode, 1)) + b'LNN4' + struct.pack('>II', size, checksum) + bytes(2)


def context(observation):
    return begin_request(observation, 1, secrets.token_bytes(32))[16:132]


def status(owner):
    raw = owner.exchange(cdb(0xce, 256), 256)
    if (len(raw) != 256 or raw[:8] != b'LNN4GST1' or struct.unpack_from('<II', raw, 8) != (1, 256) or
            zlib.crc32(raw[:252]) != struct.unpack_from('<I', raw, 252)[0] or any(raw[220:252])):
        raise ValueError('Invalid native group observation')
    state, accepted, first, packet, sector = struct.unpack_from('<5I', raw, 192)
    generation = struct.unpack_from('<Q', raw, 212)[0]
    if state > 6 or accepted > SIZE or packet != CHUNK or sector != 4096:
        raise ValueError('Unsupported native group geometry or transfer state')
    return raw, state, accepted, first, generation


def _read_status(query, deadline=None):
    """Retry only read-only Windows class I/O, retaining the first device error."""
    stop = time.monotonic() + 20
    if deadline is not None:
        stop = min(stop, deadline)
    first_error = None
    delay = .25
    while True:
        try:
            return query()
        except OSError as error:
            # NOT_READY, GEN_FAILURE, SEM_TIMEOUT, BUSY, IO_DEVICE, RETRY, TIMEOUT.
            if getattr(error, 'winerror', None) not in (21, 31, 121, 170, 1117, 1237, 1460):
                raise
            if first_error is None:
                first_error = error
            remaining = stop - time.monotonic()
            if remaining <= delay:
                if first_error is error:
                    raise
                raise first_error from error
            time.sleep(delay)
            delay = min(1., delay * 2)


def request(magic, binding, generation):
    raw = bytearray(256)
    raw[:8] = magic
    struct.pack_into('<II', raw, 8, 1, 256)
    raw[16:192] = binding
    struct.pack_into('<Q', raw, 192, generation)
    struct.pack_into('<I', raw, 252, zlib.crc32(raw[:252]))
    return bytes(raw)


def _promote(owner, payload, record):
    writer, stamp, generation, (offset, sector) = owner._file_group
    if (not writer.exclusive or os.fstat(writer.fileno()).st_size != offset or
            len(stamp) != 116 or len(payload) != SIZE or not 0 < generation < 0xffffffffffffffff or sector < 0 or sector % 8 or
            sector * 512 + SIZE > owner.identity['disk_bytes']):
        raise ValueError('Invalid whole-file group range')
    nonce = secrets.token_bytes(16)
    binding = stamp + nonce + struct.pack('<QI', sector, SIZE) + hashlib.sha256(payload).digest()
    def read_group():
        return status(owner)

    def observe(deadline=None):
        raw, state, accepted, first, current = _read_status(read_group, deadline)
        if raw[16:192] != binding:
            raise RuntimeError('Native group ownership changed')
        return state, accepted

    def send(op, packet):
        owner._group_packet = (cdb(op, len(packet), zlib.crc32(packet) if op == 0xcc else 0), packet)
        try:
            owner.exchange(owner._group_packet[0], len(packet), payload=packet)
        finally:
            owner._group_packet = None

    record('group-staging', group_nonce=nonce.hex(), group_sector=sector, group_generation=generation)
    try:
        send(0xcb, request(b'LNN4GBG1', binding, generation))
    except (RuntimeError, OSError):
        # A FAT write can invalidate the proof just before BEGIN. This host
        # has issued no COMMIT, and the target has yet to modify the disk.
        raw, state, _, _, _ = _read_status(read_group)
        if state == 6 or (state in (0, 4) and raw[16:192] != binding):
            _read_status(owner.media_state)
            return False
        raise
    state, accepted = observe()
    if state == 6:
        return False
    if (state, accepted) != (1, 0):
        raise RuntimeError('Native group staging did not start')
    for offset in range(0, SIZE, CHUNK):
        piece = payload[offset:offset + CHUNK]
        try:
            send(0xcc, b'LNN4GCH1' + nonce + struct.pack('<II', offset, len(piece)) + piece)
        except (RuntimeError, OSError):
            if observe()[0] == 6:
                _read_status(owner.media_state)
                return False
            raise
    state, accepted = observe()
    if state == 6:
        return False
    if (state, accepted) != (2, SIZE):
        raise RuntimeError('Native group staging did not finish')
    record('group-commit-attempted', group_nonce=nonce.hex(), group_sector=sector)
    pending = hashlib.sha256(nonce + struct.pack('<Q', sector) + binding[-32:]).hexdigest()
    owner.transfer._request(pending)
    deadline = time.monotonic() + 1800
    try:
        send(0xcd, request(b'LNN4GCM1', binding, generation))
    except (RuntimeError, OSError):
        # A lost command response still permits observation of this exact
        # nonce. A staged or unrecognized result retains the inspection receipt.
        if observe(deadline)[0] not in (3, 4, 6):
            raise
    while True:
        state, accepted = observe(deadline)
        if state == 6:
            current = _read_status(owner.media_state, deadline)
            if not current['ready'] or not current['budget_valid']:
                if time.monotonic() >= deadline:
                    raise RuntimeError('Declined native group has not returned to its owner')
                time.sleep(.1)
                continue
            if owner.transfer._pending == pending:
                if current['maintenance_nonce'] == pending:
                    raise RuntimeError('Declined native group has incomplete maintenance')
                owner.transfer._pending = None
            return False
        if state == 4 and accepted == SIZE:
            current = _read_status(owner.media_state, deadline)
            if not current['ready'] or not current['budget_valid']:
                if time.monotonic() >= deadline:
                    raise RuntimeError('Durable native group has not returned to its owner')
                time.sleep(.1)
                continue
            if owner.transfer._pending is not None or current['maintenance_nonce'] != pending:
                raise RuntimeError('Durable group failed its final maintenance identity check')
            return True
        if state != 3 or accepted != SIZE or time.monotonic() >= deadline:
            raise RuntimeError('Native group commit requires inspection')
        time.sleep(.1)
