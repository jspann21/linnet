"""Immutable candidate data for a fresh Nano Recovery build; no device I/O.

The record identifies a block to exclude on matching hardware. Native owners
independently verify current Apple control ownership and the exclusion.
"""
from pathlib import Path
import hashlib
import struct
import zlib

MAGIC = b'LNN4IQR1'
SIZE = 512
MODE_MAGIC = b'LNN4IQM1'
MODE_END = b'LNN4MEND'
VERIFIED_REMAP_MODE = MODE_MAGIC + struct.pack('<2I', 1, 1) + MODE_END
DEVICE_VFL_MODE = MODE_MAGIC + struct.pack('<2I', 1, 2) + MODE_END


def decode(record):
    if not isinstance(record, bytes) or len(record) != SIZE:
        raise ValueError('Select one complete Nano quarantine candidate record')
    fields = struct.unpack_from('<10I', record, 8)
    version, size, reason, ce, vb, pb, row, blocks, ppb, physical = fields
    if (record[:8] != MAGIC or (version, size, reason) != (1, SIZE, 1) or
            ce >= 4 or not 128 <= blocks <= 8192 or ppb != 128 or
            not 0 < vb < blocks or not 0 < pb < blocks or row // ppb != pb or
            physical not in (4224, 4314) or any(record[256:508]) or
            zlib.crc32(record[:508]) != struct.unpack_from('<I', record, 508)[0]):
        raise ValueError('Invalid preventive Nano quarantine candidate')
    chips = [record[48 + 12*n:60 + 12*n] for n in range(4)]
    factories = [record[96 + 32*n:128 + 32*n] for n in range(4)]
    history = record[224:256]
    if (any(chip in (bytes(12), b'\xff' * 12) for chip in chips) or
            any(digest in (bytes(32), b'\xff' * 32) for digest in [*factories, history])):
        raise ValueError('Nano quarantine candidate lacks hardware or historical identity')
    return dict(format='linnet-n58-initial-quarantine-candidate-v1',
                reason='preventive-historical-erased-bit', ce=ce, virtual_block=vb,
                physical_block=pb, row=row, blocks=blocks, pages_per_block=ppb,
                physical_bytes=physical, chip_ids=[chip.hex() for chip in chips],
                factory_sha256=[digest.hex() for digest in factories],
                historical_merge_sha256=history.hex(), sha256=hashlib.sha256(record).hexdigest(),
                write_authority=False)


def encode(candidate):
    if candidate.get('reason') != 'preventive-historical-erased-bit':
        raise ValueError('Select the explicit preventive historical observation reason')
    record = bytearray(SIZE)
    record[:8] = MAGIC
    struct.pack_into('<10I', record, 8, 1, SIZE, 1, candidate['ce'], candidate['virtual_block'],
                     candidate['physical_block'], candidate['row'], candidate['blocks'],
                     candidate['pages_per_block'], candidate['physical_bytes'])
    chips, factories = candidate['chip_ids'], candidate['factory_sha256']
    if len(chips) != 4 or len(factories) != 4:
        raise ValueError('All four Nano chip and factory identities are required')
    for index, value in enumerate(chips):
        data = bytes.fromhex(value)
        if len(data) != 12:
            raise ValueError('A complete Nano chip identity is required')
        record[48 + 12*index:60 + 12*index] = data
    for index, value in enumerate(factories):
        data = bytes.fromhex(value)
        if len(data) != 32:
            raise ValueError('A complete Nano factory digest is required')
        record[96 + 32*index:128 + 32*index] = data
    history = bytes.fromhex(candidate['historical_merge_sha256'])
    if len(history) != 32:
        raise ValueError('A complete historical merge record digest is required')
    record[224:256] = history
    struct.pack_into('<I', record, 508, zlib.crc32(record[:508]))
    result = bytes(record)
    decode(result)
    return result


def load(path):
    path = Path(path)
    if path.is_symlink() or not path.is_file() or path.stat().st_size != SIZE:
        raise ValueError('Select a fixed host Nano quarantine record')
    record = path.read_bytes()
    decode(record)
    return record


def extract(image):
    """Find identical validated records in an image and its embedded Recovery."""
    found, offset = set(), 0
    while True:
        offset = image.find(MAGIC, offset)
        if offset < 0:
            break
        record = image[offset:offset + SIZE]
        offset += len(MAGIC)
        try:
            decode(record)
        except ValueError:
            # The codec's own magic literal is not an enrollment record.
            continue
        found.add(record)
    if len(found) > 1:
        raise ValueError('Embedded Nano quarantine candidates disagree')
    return next(iter(found), None)


def require_portable_image(image):
    """Reject factory-map enrollment in software distributed to other devices."""
    # A compiler can emit the eight-byte magic as a standalone literal. The
    # header identifies damaged enrollment records without trusting their CRC.
    if MAGIC + struct.pack('<2I', 1, SIZE) in image or extract(image) is not None:
        raise ValueError('Nano package contains device-specific NAND enrollment')


def admission_mode(image, *, paired=False):
    """Read the immutable executable's mode, separately from an appended R.

    This is package compatibility, never physical remap or write admission.
    Both the OS and its independently validated paired Recovery must declare
    the same policy.
    """
    if not isinstance(image, bytes) or not 1 <= len(image) <= 0x500000:
        raise ValueError('Select bounded Nano image bytes for its admission mode')
    scope = image
    if paired:
        from tools.studio.nano4_native_update import _recovery
        recovery = _recovery(image)
        if recovery is not None:
            scope = image[:-(96 + recovery['bytes'])]
            if admission_mode(scope) != admission_mode(image[-recovery['bytes']:]):
                raise ValueError('Nano OS and paired Recovery admission modes differ')
    # The compiler can emit the first two comparison words in an instruction
    # literal pool. A versioned record/end marker distinguishes actual data
    # from that fragment. Unknown, damaged and duplicate records still refuse.
    mode,offset='control-only',0
    while (offset:=scope.find(MODE_MAGIC,offset))!=-1:
        record=scope[offset:offset+24]
        if record[8:12]==struct.pack('<I',1) or record[16:24]==MODE_END:
            if mode!='control-only':
                raise ValueError('Ambiguous immutable Nano admission mode')
            if record==DEVICE_VFL_MODE:
                mode='device-vfl'
            elif record==VERIFIED_REMAP_MODE:
                mode='verified-remap-only'
            else:
                raise ValueError('Invalid immutable Nano admission mode record')
        offset+=len(MODE_MAGIC)
    if mode=='device-vfl':
        require_portable_image(scope)
    if mode=='verified-remap-only' and extract(scope) is None:
        raise ValueError('Verified-remap admission requires its immutable quarantine record')
    return mode


def applies(record, root, evidence):
    """Match a block exclusion to the independently audited hardware.

    Malformed policy, Root or ADM1 data raises an error. A valid nonmatching
    identity selects ordinary policy.
    """
    candidate=decode(record)
    if (not isinstance(root,bytes) or len(root)!=4096 or root[:8]!=b'LNN4JRT4' or
            zlib.crc32(root[:1020])!=struct.unpack_from('<I',root,1020)[0] or
            not isinstance(evidence,bytes) or len(evidence)!=1024 or evidence[:8]!=b'LNN4ADM1' or
            struct.unpack_from('<2I',evidence,8)!=(1,1024) or
            zlib.crc32(evidence[:1020])!=struct.unpack_from('<I',evidence,1020)[0]):
        raise ValueError('Historical rule requires a complete native Root and admission evidence')
    blocks,physical,usable=struct.unpack_from('<3I',root,32)
    if (not 128<=blocks<=8192 or physical not in (4224,4314) or not 23<usable<=blocks or
            (blocks,physical,usable)!=struct.unpack_from('<3I',evidence,28) or
            root[592:720]!=evidence[304:432]):
        raise ValueError('Historical rule hardware differs from native admission')
    chips=[root[88+12*n:100+12*n] for n in range(4)]
    factories=[root[592+32*n:624+32*n] for n in range(4)]
    if len(set(chips))!=1 or any(value in (bytes(len(value)),b'\xff'*len(value)) for value in (*chips,*factories)):
        raise ValueError('Historical rule lacks a complete live hardware identity')
    return ((blocks,physical)==(candidate['blocks'],candidate['physical_bytes']) and
            [v.hex() for v in chips]==candidate['chip_ids'] and
            [v.hex() for v in factories]==candidate['factory_sha256'])


def initial_control_check(image, evidence, observation=None, *, root=None):
    """Catch an incompatible control layout before initial Root publication.

    This uses independently validated native admission evidence. A match does
    not replace Recovery's physical ownership, pin, or allocator checks.
    """
    record = extract(image)
    if record is None:
        return None
    candidate = decode(record)
    if (not isinstance(evidence, bytes) or len(evidence) != 1024 or
            evidence[:8] != b'LNN4ADM1' or struct.unpack_from('<2I', evidence, 8) != (1, 1024) or
            zlib.crc32(evidence[:1020]) != struct.unpack_from('<I', evidence, 1020)[0]):
        raise ValueError('Invalid native control admission evidence')
    controls = list(struct.unpack_from('<3H', evidence, 64))
    usable = struct.unpack_from('<I', evidence, 36)[0]
    if len(set(controls)) != 3 or any(not 0 < block < usable for block in controls):
        raise ValueError('Invalid native Apple control layout')
    if root is not None and not applies(record,root,evidence):
        value=observation if isinstance(observation,dict) else {}
        compatible=(value.get('state')=='not-applicable' and value.get('write_authority') is False and
            value.get('candidate_sha256')==candidate['sha256'] and
            value.get('admission_sha256')==hashlib.sha256(evidence).hexdigest() and
            value.get('proposal_sha256')==hashlib.sha256(root).hexdigest())
        return dict(format='linnet-n58-initial-policy-applicability-v1',compatible=compatible,
            historical_rule_applies=False,ordinary_native_audits_required=True,
            candidate_sha256=candidate['sha256'],evidence_sha256=hashlib.sha256(evidence).hexdigest(),
            write_authority=False)
    if admission_mode(image)=='verified-remap-only':
        # Reject an obviously incompatible proposal before asking its native
        # publisher. This classification does not prove the selected VFL group,
        # all-owner exclusion or R pins; the publisher must re-prove those.
        value=observation if isinstance(observation,dict) else {}
        blocks=struct.unpack_from('<I',evidence,28)[0]
        compatible=(value.get('state')=='classified' and value.get('write_authority') is False and
            value.get('candidate_sha256')==candidate['sha256'] and
            value.get('admission_sha256')==hashlib.sha256(evidence).hexdigest() and
            (value.get('ce'),value.get('virtual_block'),value.get('historical_physical_block'))==
                (candidate['ce'],candidate['virtual_block'],candidate['physical_block']) and
            value.get('virtual_remapped') is True and value.get('current_spare') is True and
            type(value.get('current_physical_block')) is int and
            usable<=value['current_physical_block']<blocks and
            value.get('historical_physical_virtual_owner') is None and
            value.get('historical_physical_owner') is None and
            all(value.get(key) is False for key in ('current_factory_excluded','current_ring',
                'historical_factory_excluded','historical_ring','historical_spare')))
        return dict(format='linnet-n58-initial-remap-check-v1',compatible=compatible,
                    admission_mode='verified-remap-only',native_remap_proof_required=True,
                    candidate_sha256=candidate['sha256'],evidence_sha256=hashlib.sha256(evidence).hexdigest(),
                    write_authority=False)
    return dict(format='linnet-n58-initial-control-check-v1',
                compatible=controls.count(candidate['virtual_block']) == 1,
                required_control_block=candidate['virtual_block'], current_control_blocks=controls,
                candidate_sha256=candidate['sha256'], evidence_sha256=hashlib.sha256(evidence).hexdigest(),
                write_authority=False)


def observation(wire, root, evidence, image):
    """Decode fixed-target mapper evidence; this never makes a write decision.

    The proposal was independently validated by the caller. Recovery pins are
    unavailable until capture, so even an unmapped target is not admission.
    """
    if (not isinstance(wire, bytes) or len(wire) != 256 or wire[:8] != b'LNN4IQO1' or
            struct.unpack_from('<2I', wire, 8) != (1, 256) or
            struct.unpack_from('<I', wire, 252)[0] != zlib.crc32(wire[:252]) or
            not isinstance(root, bytes) or len(root) != 4096 or
            not isinstance(evidence, bytes) or len(evidence) != 1024 or
            evidence[:8] != b'LNN4ADM1' or
            struct.unpack_from('<I', evidence, 1020)[0] != zlib.crc32(evidence[:1020])):
        raise ValueError('Invalid native quarantine observation')
    values = struct.unpack_from('<18I', wire, 16)
    state, epoch, admission_epoch, ce, vb, historical, physical, alias = values[:8]
    if (state not in (0, 1, 2) or (epoch, admission_epoch) != struct.unpack_from('<2I', evidence, 16) or
            wire[88:120] != evidence[112:144] or
            wire[120:152] != hashlib.sha256(evidence).digest() or
            wire[152:184] != hashlib.sha256(root).digest() or
            struct.unpack_from('<I', wire, 84)[0] != 0xffffffff or any(wire[248:252])):
        raise ValueError('Native quarantine observation differs from its proposal or mapper')
    record = extract(image)
    if wire[184:216] != hashlib.sha256(record if record is not None else bytes(512)).digest():
        raise ValueError('Native quarantine observation differs from the selected policy')
    result = dict(format='linnet-n58-initial-quarantine-observation-v1',
        state=('absent', 'classified', 'unknown')[state], epoch=epoch,
        admission_epoch=admission_epoch, proposal_sha256=wire[152:184].hex(),
        admission_sha256=wire[120:152].hex(), mapper_sha256=wire[88:120].hex(),
        candidate_sha256=wire[184:216].hex(), pin_membership='not-observed',
        write_authority=False, sha256=hashlib.sha256(wire).hexdigest())
    if record is None:
        if state != 0 or wire[28:84] != b'\xff'*56 or wire[216:248] != b'\xff'*32:
            raise ValueError('Unexpected observation without a quarantine candidate')
        return result
    if state == 0:
        if (wire[28:84]!=b'\xff'*56 or wire[216:248]!=b'\xff'*32 or applies(record,root,evidence)):
            raise ValueError('Native quarantine observation omitted an applicable candidate')
        result['state']='not-applicable'
        return result
    candidate = decode(record)
    if state == 2:
        return result
    blocks, usable = struct.unpack_from('<I', evidence, 28)[0], struct.unpack_from('<I', evidence, 36)[0]
    free_count = struct.unpack_from('<I', evidence, 60)[0]
    if blocks not in (4096, 8192) or not 23 < usable <= blocks or not 1 <= free_count <= 20:
        raise ValueError('Invalid quarantine observation geometry')
    if ((ce, vb, historical) != (candidate['ce'], candidate['virtual_block'], candidate['physical_block']) or
            not 0 < physical < blocks or alias != 0xffffffff and not 0 <= alias < usable or
            wire[216:248] != evidence[176+32*ce:208+32*ce]):
        raise ValueError('Native quarantine target or VFL identity differs')
    def owner(at, block):
        role, logical, slot, pages = struct.unpack_from('<4I', wire, at)
        if block == 0xffffffff:
            if (role, logical, slot, pages) != (0xffffffff, 0xffffffff, 0xffffffff, 0):
                raise ValueError('Unmapped physical target has an invented owner')
            return None
        if (role not in (0, 1, 2, 3) or
                role in (0, 1) and (logical, slot, pages) != (0xffffffff, 0xffffffff, 0) or
                role == 2 and (logical >= usable-23 or slot != 0xffffffff or pages) or
                role == 3 and (logical >= usable-23 or slot >= 18 or not 1 <= pages <= 512)):
            raise ValueError('Invalid native quarantine ownership classification')
        controls = struct.unpack_from('<3H', evidence, 64)
        free = [struct.unpack_from('<H', evidence, 464+12*n)[0] for n in range(free_count)]
        if (role == 0) != (block in free) or (role == 1) != (block in controls):
            raise ValueError('Native quarantine owner contradicts admission evidence')
        return dict(role=('free', 'control', 'base', 'winning-log')[role],
                    logical=None if logical == 0xffffffff else logical,
                    log_index=None if slot == 0xffffffff else slot, winning_pages=pages)
    flags = struct.unpack_from('<I', wire, 80)[0]
    if flags & ~511 or bool(flags & 1) != (physical != historical) or (physical == historical) != (alias == vb):
        raise ValueError('Native quarantine mapping flags disagree')
    result.update(ce=ce, virtual_block=vb, historical_physical_block=historical,
        current_physical_block=physical, historical_physical_virtual_owner=None if alias == 0xffffffff else alias,
        virtual_owner=owner(48, vb), historical_physical_owner=owner(64, alias),
        vfl_sha256=wire[216:248].hex(), virtual_remapped=bool(flags & 1),
        current_factory_excluded=bool(flags & 2), current_spare=bool(flags & 4), current_ring=bool(flags & 8),
        historical_factory_excluded=bool(flags & 16), historical_spare=bool(flags & 32), historical_ring=bool(flags & 64),
        virtual_base_closed=bool(flags & 128), historical_base_closed=bool(flags & 256))
    return result


def source(record):
    decode(record)
    return ('#include <stdint.h>\n'
            'const uint8_t ln_n58_initial_quarantine_policy[512] = {' +
            ','.join(str(value) for value in record) + '};\n')
