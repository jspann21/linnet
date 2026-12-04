"""Validate provisional Root-absent R placement; no write or OPEN authority."""
import hashlib
import struct
import zlib


def _sha(data):
    return hashlib.sha256(data).digest()


def placement(wire, table, root, evidence, boot_hashes, image):
    """Bind the independently acquired native report and complete R map.

    The caller already validates the canonical proposal, ADM1 and lifetime.
    Physical reads and root absence remain observations by that native owner.
    This parser checks every table slice, coverage and whole-block deny bit.
    """
    if (not isinstance(wire, bytes) or len(wire) != 352 or wire[:8] != b'LNN4RPO1' or
            struct.unpack_from('<2I', wire, 8) != (1, 352) or any(wire[320:348]) or
            struct.unpack_from('<I', wire, 348)[0] != zlib.crc32(wire[:348]) or
            not isinstance(root, bytes) or len(root) != 4096 or
            not isinstance(evidence, bytes) or len(evidence) != 1024 or
            not isinstance(boot_hashes, bytes) or len(boot_hashes) != 128):
        raise ValueError('Invalid provisional Nano recovery placement')
    epoch, mapping, size, entries, copied, protected, corrected, flags, authority, ce, block, intersects = struct.unpack_from('<12I', wire, 16)
    if (not 0 < epoch < 0xffffffff or mapping != epoch or
            epoch != struct.unpack_from('<I', evidence, 16)[0] or
            not 1 <= entries <= 1024 or size != 132+12*entries or
            copied != struct.unpack_from('<I', root, 936)[0] or not 1 <= protected <= entries or
            corrected > entries*8*13 or flags != 15 or authority or
            wire[64:96] != _sha(root) or wire[96:128] != _sha(evidence) or
            wire[160:192] != root[972:1004] or wire[224:256] != _sha(boot_hashes) or
            wire[256:288] != root[788:820] or
            wire[192:224] != _sha(b'LNN4RPO1'+_sha(root)+evidence+boot_hashes)):
        raise ValueError('Provisional recovery placement differs from its native proposal')
    if (not isinstance(table, bytes) or len(table) != size or table[:8] != b'LNN4RMP1' or
            struct.unpack_from('<6I', table, 8) != (1, 128, size, copied, entries, struct.unpack_from('<I', root, 896)[0]) or
            table[32:64] != root[788:820] or table[64:96] != wire[192:224] or
            table[96:128] != root[972:1004] or _sha(table) != wire[128:160] or
            struct.unpack_from('<I', table, size-4)[0] != zlib.crc32(table[:-4])):
        raise ValueError('Provisional recovery table differs from its complete reference')
    blocks = struct.unpack_from('<I', root, 32)[0]
    pins = bytearray(4096)
    slices, ranges, remaining = [], {}, copied
    for index in range(entries):
        row, offset, count, bank, padding = struct.unpack_from('<IHHB3s', table, 128+12*index)
        if (bank >= 4 or not 128 <= row < blocks*128 or offset % 512 or offset >= 4096 or
                not 0 < count <= min(4096-offset, remaining) or padding != bytes(3) or
                (index != entries-1 and count % 512)):
            raise ValueError('Invalid provisional recovery slice')
        key = bank, row
        if any(offset < end and start < offset+count for start, end in ranges.get(key, ())):
            raise ValueError('Overlapping provisional recovery slices')
        ranges.setdefault(key, []).append((offset, offset+count))
        physical = row//128
        pins[bank*1024+physical//8] |= 1 << (physical % 8)
        slices.append(dict(ce=bank, row=row, offset=offset, bytes=count))
        remaining -= count
    if remaining or sum(value.bit_count() for value in pins) != protected or _sha(pins) != wire[288:320]:
        raise ValueError('Provisional recovery coverage or whole-block deny set differs')
    from .nano4_initial_quarantine import extract, decode, applies
    candidate = extract(image)
    if candidate is None or not applies(candidate,root,evidence):
        if (ce, block, intersects) != (4, 0xffffffff, 0xffffffff):
            raise ValueError('Unexpected recovery intersection without a fixed candidate')
        intersection = None
    else:
        target = decode(candidate)
        if (ce, block) != (target['ce'], target['physical_block']) or intersects not in (0, 1):
            raise ValueError('Provisional recovery intersection differs from the fixed candidate')
        intersection = bool(pins[ce*1024+block//8] & (1 << (block % 8)))
        if intersects != int(intersection):
            raise ValueError('Provisional recovery intersection differs from its slices')
    return dict(format='linnet-n58-provisional-recovery-placement-v1', epoch=epoch,
        mapping_epoch=mapping, proposal_sha256=wire[64:96].hex(), admission_sha256=wire[96:128].hex(),
        map_sha256=wire[128:160].hex(), recovery_sha256=wire[160:192].hex(),
        installation_id=wire[256:288].hex(), map_bytes=size, entries=entries,
        recovery_bytes=copied, protected_blocks=protected, corrected_bits=corrected,
        candidate_intersects_recovery=intersection, slices=slices,
        root_absent_observed=True, fresh_read_only_FAT=True, independent_physical_reads=2,
        provisional=True, registered_writer_pins=False, write_authority=False,
        sha256=_sha(wire).hex())
