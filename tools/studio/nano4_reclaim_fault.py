"""Fixed retained PREFIX diagnostics and one explicit known-idle restart.

A complete capture is not a verified reboot, copy completion, NAND admission,
or permission to replay the failed maintenance operation.
"""
import hashlib
import os
from pathlib import Path
import re
import struct
import zlib


def _observation(value):
    if (not value.get('reclaim_fault_supported') or value.get('phase') != 8 or
            value.get('error') != 48 or value.get('unsafe') or
            value.get('maintenance_result') != 4 or value.get('flags', 0) & 0x5c != 0x5c):
        raise ValueError('Select one advertised, known-idle terminal PREFIX failure')


def decode_pages(pages, observation):
    _observation(observation)
    if not isinstance(pages, (tuple, list)) or len(pages) != 5:
        raise ValueError('Expected all five retained fault pages')
    header = None
    pieces = []
    for index, wire in enumerate(pages):
        if (not isinstance(wire, bytes) or len(wire) != 4096 or wire[:8] != b'LNN4RPF1' or
                struct.unpack_from('<2I', wire, 8) != (1, 4096) or
                zlib.crc32(wire[:4092]) != struct.unpack_from('<I', wire, 4092)[0] or
                any(wire[376:512])):
            raise ValueError('Invalid retained fault page')
        number, count, total, offset, size, views = struct.unpack_from('<6I', wire, 352)
        expected_size = min(3580, 17408 - index * 3580)
        if ((number, count, total, offset, size, views) != (index, 5, 17408, index * 3580, expected_size, 4) or
                any(wire[512 + size:4092])):
            raise ValueError('Invalid retained fault page boundaries')
        if header is None:
            header = wire[:352]
        elif header != wire[:352]:
            raise ValueError('Retained fault identity changed across pages')
        pieces.append(wire[512:512 + size])
    for at, key in ((16, 'build_id'), (48, 'installation_id'), (80, 'root_sha256'), (128, 'maintenance_nonce')):
        value = header[at:at + 32].hex()
        if value in ('0' * 64, 'f' * 64) or value != observation[key]:
            raise ValueError('Retained fault ' + key + ' differs from the selected owner')
    generation, running, epoch = struct.unpack_from('<QII', header, 112)
    if (generation != observation['root_generation'] or running != observation['running_generation'] or
            epoch != observation['source_epoch']):
        raise ValueError('Retained fault belongs to another Root, boot or source epoch')
    fields = struct.unpack_from('<16I', header, 160)
    phase, error, reclaim_epoch, member, part, ce, row, first_member, first_part, first_ce, first_row, physical, difference, samples, mismatches, valid = fields
    limit = observation.get('snapshot_parts') or 64
    if (phase != 8 or error != 48 or reclaim_epoch != epoch or member >= 3 or first_member >= 3 or
            not 0 < limit <= 64 or part > limit or first_part > limit or ce >= 4 or first_ce >= 4 or
            row >= 8192 * 128 or first_row >= 8192 * 128 or row % 128 != part or first_row % 128 != first_part or
            (first_member, first_part) > (member, part) or physical not in (4224, 4314) or
            difference >= physical or not 2 <= samples <= 4 or mismatches != 2 or valid != 1):
        raise ValueError('Invalid retained PREFIX failure cursor')
    blob = b''.join(pieces)
    raw = tuple(blob[n * 4352:(n + 1) * 4352] for n in range(4))
    for n, view in enumerate(raw):
        if hashlib.sha256(view).digest() != header[224 + n * 32:256 + n * 32] or view[physical:] != b'\xff' * (4352 - physical):
            raise ValueError('Retained fault view hash or normalized padding differs')
    first_differences = [n for n in range(physical) if raw[2][n] != raw[3][n]]
    if raw[0] == raw[1] or not first_differences or first_differences[0] != difference:
        raise ValueError('Retained views do not contain the reported mismatch')
    return dict(header=header, views=raw, blob_sha256=hashlib.sha256(blob).hexdigest(),
                header_sha256=hashlib.sha256(header).hexdigest(), physical_bytes=physical,
                current=dict(member=member, part=part, ce=ce, row=row),
                first=dict(member=first_member, part=first_part, ce=first_ce, row=first_row, difference=difference),
                samples=samples, mismatches=mismatches, diagnostic_only=True, NAND_write_authority=False)


def restart_request(decoded):
    header = decoded['header']
    if not isinstance(header, bytes) or len(header) != 352:
        raise ValueError('Expected one completely decoded fault capture')
    blob = b''.join(decoded['views'])
    if (len(blob) != 17408 or hashlib.sha256(blob).hexdigest() != decoded['blob_sha256'] or
            hashlib.sha256(header).hexdigest() != decoded['header_sha256']):
        raise ValueError('Retained capture changed before restart selection')
    result = bytearray(256)
    result[:8] = b'LNN4RFR1'
    struct.pack_into('<2I', result, 8, 1, 256)
    result[16:160] = header[16:160]
    result[160:192] = hashlib.sha256(blob).digest()
    result[192:224] = hashlib.sha256(header).digest()
    struct.pack_into('<I', result, 252, zlib.crc32(result[:252]))
    return bytes(result)


def decode_mailbox(mailbox, observation):
    """Bind the independently retained terminal C2 record to this C0 owner."""
    from tools.link.nano4_native_os import decode_media_fault
    _observation(observation)
    value = decode_media_fault(mailbox, expected_build=observation['build_id'],
                               expected_generation=observation['running_generation'])
    for name, key in (('installation_id', 'installation_id'), ('root_sha256', 'root_sha256'),
                      ('root_generation', 'root_generation'), ('source_epoch', 'source_epoch'),
                      ('nonce', 'maintenance_nonce')):
        if value[name] != observation[key]:
            raise ValueError('Retained C2 identity differs from the selected fault owner')
    required = dict(phase=8, error=48, result=4, metadata_phase=7, metadata_error=4,
                    publication_phase=6, publication_complete=1, verified_leases=7,
                    dma_idle=1, job_started=1)
    zero = ('unsafe', 'source_active', 'source_unsafe', 'io_busy', 'io_pending',
            'io_mutating', 'io_unsafe', 'metadata_active', 'metadata_complete',
            'metadata_erased', 'data_active', 'media_resume', 'publication_error',
            'publication_active')
    if any(value[key] != number for key, number in required.items()) or any(value[key] for key in zero):
        raise ValueError('Retained C2 is not the known-idle PREFIX failure')
    return value


def capture(identity, output, *, restart=False):
    """Save independent fixed views before a one-shot restart request.

    An uncertain restart ACK is returned for fresh observation; this function
    never repeats C4 or the failed C1/copy and never claims reboot completion.
    """
    from tools.studio.nano4_native_msc import VolumeOwner
    from tools.studio.installer import _save
    if type(restart) is not bool:
        raise ValueError('Select whether this capture requests one restart')
    root = Path(output).resolve()
    drive = identity.get('drive', '')
    if not re.fullmatch('[A-Za-z]:', drive) or not re.fullmatch('[A-Za-z]:', root.drive) or root.drive.casefold() == drive.casefold():
        raise ValueError('Select a new local host capture outside the Nano')
    root.mkdir(exist_ok=False)
    state = dict(passed=False, phase='preflight', capture_complete=False, USB_session_closed=True,
                 restart_attempted=False, restart_acknowledged=False, restart_verified=False,
                 automatic_mutation_replay=False, NAND_write_authority=False, files={})
    def save(phase, **values):
        state.update(phase=phase, **values)
        _save(root / 'receipt.json', state, durable=True)
    def store(name, data):
        with (root / name).open('xb', buffering=0) as stream:
            if stream.write(data) != len(data):
                raise OSError('Incomplete host diagnostic write')
            os.fsync(stream.fileno())
        state['files'][name] = dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        save('retained-sample-preserved')
    try:
        save('opening-diagnostic-owner', USB_session_closed=False)
        with VolumeOwner(identity, locked=True, diagnostic_only=True) as owner:
            serial = owner.exchange(bytes((0x12, 1, 0x80, 0, 20, 0)), 20)
            if serial[1:4] != bytes((0x80, 0, 16)) or serial[4:20].decode('ascii') != identity['disk_serial']:
                raise ValueError('Diagnostic SCSI serial differs from the guarded Nano')
            before = owner.media_state()
            _observation(before)
            if before != owner.media_state():
                raise ValueError('Terminal owner is not stable')
            mailbox_cdb = b'\xc2\x01LNN4' + (4096).to_bytes(4, 'big') + bytes(6)
            mailbox = owner.exchange(mailbox_cdb, 4096)
            store('C2-first.bin', mailbox)
            second = owner.exchange(mailbox_cdb, 4096)
            store('C2-second.bin', second)
            if mailbox != second:
                raise ValueError('Terminal C2 record changed')
            retained = decode_mailbox(mailbox, before)
            samples = []
            for pass_number in range(2):
                pages = []
                for chunk in range(5):
                    cdb = b'\xc3\x01LNN4' + (4096).to_bytes(4, 'big') + bytes((chunk,)) + bytes(5)
                    value = owner.exchange(cdb, 4096)
                    store('C3-' + str(pass_number) + '-' + str(chunk) + '.bin', value)
                    pages.append(value)
                samples.append(tuple(pages))
            if samples[0] != samples[1] or owner.media_state() != before:
                raise ValueError('Retained failure changed during independent capture')
            decoded = decode_pages(samples[0], before)
            for name, data in zip(('current-expected.raw', 'current-actual.raw', 'first-expected.raw', 'first-actual.raw'), decoded['views']):
                store(name, data)
            detail = {key: value for key, value in decoded.items() if key not in ('header', 'views')}
            save('verified-known-idle-fault-capture', passed=True, capture_complete=True,
                 observation=before, maintenance=retained, fault=detail)
            if restart:
                request = restart_request(decoded)
                store('restart-request.bin', request)
                owner._reclaim_restart_token = request
                save('one-restart-request-attempted', restart_attempted=True)
                owner.exchange(b'\xc4\x01LNN4' + (256).to_bytes(4, 'big') + bytes(6), 256, payload=request)
                save('restart-request-acknowledged', restart_acknowledged=True)
        save('restart-request-acknowledged' if restart else 'verified-readonly-fault-capture', USB_session_closed=True)
    except Exception as error:
        if state['capture_complete'] and state['restart_attempted']:
            save('restart-ack-uncertain', passed=True, error_type=type(error).__name__, detail=str(error), USB_session_closed=True)
        else:
            save('inspection-required', passed=False, error_type=type(error).__name__, detail=str(error), USB_session_closed=True)
            raise
    return state
