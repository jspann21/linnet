"""Read-only Nano 4G VSVFL investigation; never authorizes installation.

Hardware format reference: target boot-route.toml pins the public review stack.
Parity is checked exactly, without correcting errors or modifying the medium.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from tools.link.nano4_image import _GENERATOR
from tools.link.nano4_monitor import _runtime_artifacts, _nand_reference, _output, connect, raw_page

_BCH = {13: 0x115F914E07B0C138741C5C4FB23, 26: _GENERATOR}


def _parity(data, size):
    bits = size * 8
    remainder = int.from_bytes(data, 'big') << bits
    while remainder.bit_length() > bits:
        remainder ^= _BCH[size] << (remainder.bit_length() - bits - 1)
    return remainder.to_bytes(size, 'big')


def decode_page(raw):
    """Require all eight codewords to match exactly and one unique format."""
    matches = []
    for size in _BCH:
        offset, sectors = 10, []
        for sector in range(8):
            parity, data = raw[offset:offset + size], raw[offset + size:offset + size + 512]
            # Metadata is stored first, but is appended to data in the BCH word.
            codeword = data + raw[:10] if sector == 0 else data
            if len(data) != 512 or _parity(codeword, size) != parity:
                break
            sectors.append(data)
            offset += size + 512
        if len(sectors) == 8:
            matches.append((b''.join(sectors), raw[:10], size))
    if len(matches) != 1:
        raise ValueError('Page has no unique exact BCH format; correction is not implemented')
    return matches[0]


def one_way_pool(data, *, blocks, usable, pool):
    if not 0 < usable <= pool < blocks or blocks - pool > 820:
        raise ValueError('One-way VSVFL pool exceeds the complete mapping table')
    remaps, bad = {}, set()
    for slot, value in enumerate(struct.unpack_from('<820H', data, 0x26)[:blocks - pool]):
        if value == 0xfff0:
            continue
        if value == 0xffff:
            bad.add(pool + slot)
            continue
        if value >= blocks or value in remaps:
            raise ValueError('Unknown sentinel, out-of-range source or duplicate VSVFL remap')
        remaps[value] = pool + slot
        bad.add(value)
    return remaps, bad


def context(raw, *, blocks, pages_per_block, row=None):
    data, meta, parity = decode_page(raw)
    if meta[8:10] != b'\x00\x80':
        raise ValueError('Page is not a VSVFL context')
    words = struct.unpack('<510I', data[:0x7f8])
    xor = 0xaabbccdd
    for word in words:
        xor ^= word
    if ((0xaabbccdd + sum(words)) & 0xffffffff, xor) != struct.unpack_from('<II', data, 0x7f8):
        raise ValueError('VSVFL context checksums disagree')
    if struct.unpack_from('<I', meta)[0] != struct.unpack_from('<I', data, 4)[0]:
        raise ValueError('VSVFL metadata and payload update counts disagree')
    ring = struct.unpack_from('<4H', data, 0x68e)
    usable, pool = struct.unpack_from('<2H', data, 0x696)
    vendor = struct.unpack_from('<I', data, 0x6da)[0]
    ways = {1: 1, 0x10: 2, 0x11: 2, 0x12: 2, 0x13: 4, 0x14: 2}.get(vendor & 0xffff)
    if (not ways or not 0 < usable <= pool < blocks // ways or
            len(set(ring)) != 4 or any(not 0 < b < blocks for b in ring)):
        raise ValueError('Unsupported or inconsistent VSVFL geometry')
    slots = min(blocks - pool * ways, 820)
    mapping = struct.unpack_from('<820H', data, 0x26)[:slots]
    if ways == 1:
        remaps, _ = one_way_pool(data, blocks=blocks, usable=usable, pool=pool)
        mapped_zero = 0 in remaps
    else:
        mapped_zero = 0 in mapping
    ring_index, used = struct.unpack_from('<2H', data, 0xc)
    if ring_index >= 4 or not 8 <= used <= pages_per_block or used % 8:
        raise ValueError('Invalid VSVFL active ring or committed page count')
    if row is not None:
        if (type(row) is not int or not 0 <= row < blocks * pages_per_block or
                ring[ring_index] != row // pages_per_block or
                used != (row % pages_per_block & ~7) + 8):
            raise ValueError('VSVFL context does not identify its physical commit group')
    return dict(usn=struct.unpack_from('<I', data)[0],
                update_count=struct.unpack_from('<I', data, 4)[0],
                metadata_update_count=struct.unpack_from('<I', meta)[0],
                used_pages=used, active_ring_index=ring_index,
                ring_blocks=list(ring), usable_blocks=usable, pool_start=pool,
                vendor_type=f'{vendor:08x}', ways=ways, parity_bytes=parity,
                pages_per_block=pages_per_block,
                context_sha256=hashlib.sha256(data[:0x800]).hexdigest(),
                block_zero_listed_in_pool=mapped_zero,
                block_zero_in_ring=0 in ring,
                exact_parity=True, checksums_verified=True,
                write_qualified=False)


def inspect(directory, output):
    report, _ = _runtime_artifacts(directory)
    destination = _output(output)
    destination.mkdir(exist_ok=False)
    result = dict(format='linnet-n58-vsvfl-inspection-v1', phase='selected',
                  persistent_writes=False, installation_authorized=False,
                  banks=[], captures=[],
                  scope='Selected boot blocks and VSVFL pages; not a full NAND backup')
    manifest = destination / 'manifest.json'
    def save():
        manifest.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        device, identity = connect(report['build_id'])
        result['identity'] = identity
        with device:
            first = device.control(0xc0, 0x58, length=64, timeout_ms=10000)
            if first != device.control(0xc0, 0x58, length=64, timeout_ms=10000):
                raise RuntimeError('NAND identification reads disagree')
            references = []
            for bank in range(4):
                status = struct.unpack_from('<I', first, bank * 16)[0]
                chip = first[bank * 16 + 4:bank * 16 + 16]
                if status:
                    raise ValueError(f'NAND identification failed on chip enable {bank}')
                if chip == b'\xff' * 12:
                    references.append(None)
                else:
                    references.append((chip, _nand_reference(chip.hex())))
            present = [n for n, ref in enumerate(references) if ref is not None]
            if (present not in ([0, 1], [0, 1, 2, 3]) or
                    any(references[n] != references[0] for n in present) or
                    references[0][1] is None):
                raise ValueError('Unknown, mixed, or noncontiguous NAND population')
            geometry = references[0][1]
            if geometry['page_bytes'] != 4096 or geometry['spare_bytes'] > 256:
                raise ValueError('Raw monitor window cannot inspect this geometry')
            ppb, blocks = geometry['pages_per_block'], geometry['blocks']
            cache = {}
            def read(bank, row):
                if (bank, row) not in cache:
                    raw = raw_page(device, bank, row)
                    if raw != raw_page(device, bank, row):
                        raise RuntimeError(f'Independent reads disagree: bank {bank}, row {row}')
                    filename = f'bank-{bank}-row-{row:06x}.bin'
                    with (destination / filename).open('xb') as stream:
                        stream.write(raw)
                    result['captures'].append(dict(bank=bank, row=row, file=filename,
                                                   sha256=hashlib.sha256(raw).hexdigest(),
                                                   independent_reads_match=True))
                    cache[bank, row] = raw
                return cache[bank, row]
            def candidate(bank, block, start, *, known_ring=False):
                valid, nonempty = [], False
                for page in range(start, min(start + 8, ppb)):
                    raw = read(bank, block * ppb + page)
                    nonempty |= raw[:geometry['page_bytes'] + geometry['spare_bytes']] != b'\xff' * (geometry['page_bytes'] + geometry['spare_bytes'])
                    try:
                        parsed = context(raw, blocks=blocks, pages_per_block=ppb, row=block * ppb + page)
                    except ValueError:
                        continue
                    valid.append(dict(parsed, block=block, page=page))
                if not valid:
                    if known_ring and nonempty:
                        raise ValueError('A nonempty VSVFL ring group has no valid replica')
                    return None
                if any(c['context_sha256'] != valid[0]['context_sha256'] for c in valid):
                    raise ValueError('Valid VSVFL replicas disagree within a commit group')
                return dict(valid[0], replica_pages=[c['page'] for c in valid],
                            replicas_verified=len(valid))
            for bank in present:
                print(f'Inspecting NAND bank {bank}', flush=True)
                seed = None
                for block in range(1, min(200, blocks)):
                    seed = candidate(bank, block, 0)
                    if seed:
                        break
                if seed is None:
                    raise ValueError(f'No verified VSVFL context on bank {bank}')
                commits = []
                for block in seed['ring_blocks']:
                    for start in range(0, ppb, 8):
                        found = candidate(bank, block, start, known_ring=True)
                        if found:
                            if found['ring_blocks'] != seed['ring_blocks']:
                                raise ValueError('Context ring changed within the inspection')
                            commits.append(found)
                if not commits:
                    raise ValueError('No verified VSVFL ring commit')
                counts = [c['metadata_update_count'] for c in commits]
                if not min(counts) or max(counts) - min(counts) >= 0x80000000:
                    raise ValueError('VSVFL update-counter wrap is not qualified')
                latest = min(commits, key=lambda c: c['metadata_update_count'])
                peers = [c for c in commits if c['metadata_update_count'] == latest['metadata_update_count']]
                if any(c['context_sha256'] != latest['context_sha256'] for c in peers):
                    raise ValueError('Newest context selection is ambiguous')
                stride = geometry['page_bytes'] + geometry['spare_bytes']
                boot = b''.join(read(bank, row)[:stride] for row in range(ppb))
                entry = dict(bank=bank, chip_id=references[bank][0].hex(), geometry=geometry,
                             latest_context=latest, verified_contexts=commits,
                             boot_block_sha256=hashlib.sha256(boot).hexdigest(),
                             boot_block_fully_erased=boot == b'\xff' * len(boot),
                             independent_reads_match=True, write_qualified=False)
                result['banks'].append(entry)
                save()
                print(f'Bank {bank}: context and complete boot block captured', flush=True)
        result['phase'] = 'captured'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = inspect(args.directory, args.output)
    print(json.dumps(dict(phase=result['phase'], banks=len(result['banks']),
                          persistent_writes=False, installation_authorized=False)))


if __name__ == '__main__':
    main()
