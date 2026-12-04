"""Typed installed-R provenance, diagnostic only; no raw reader or write grant."""
import struct
import zlib


def decode(raw, identity):
    if (not isinstance(raw, bytes) or len(raw) != 1024 or raw[:8] != b'LNN4RMO1' or
            struct.unpack_from('<2I', raw, 8) != (1, 1024) or
            struct.unpack_from('<I', raw, 1020)[0] != zlib.crc32(raw[:1020]) or
            any(raw[352:368]) or any(raw[1016:1020])):
        raise ValueError('Invalid Nano recovery-map observation')
    names = ('build_id', 'installation_id', 'root_sha256', 'map_sha256',
             'base_sha256', 'lease_sha256', 'recovery_sha256')
    result = {name: raw[16+32*i:48+32*i].hex() for i, name in enumerate(names)}
    if any(result[name] in ('0'*64, 'f'*64) for name in names):
        raise ValueError('Missing Nano recovery-map identity')
    root, = struct.unpack_from('<Q', raw, 240)
    boot, running, epoch, entries, first, count, original, matches = struct.unpack_from('<8I', raw, 248)
    physical = list(struct.unpack_from('<4I', raw, 280))
    capture_root = raw[296:328].hex()
    capture_generation, = struct.unpack_from('<Q', raw, 328)
    flags, logical, current, owner = struct.unpack_from('<4I', raw, 336)
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'os' or
            result['build_id'] != identity['build_id'] or running != identity['generation'] or
            not 0 < running <= boot < 0xffffffff or not 0 < epoch < 0xffffffff or
            not 0 < capture_generation <= root < 0xffffffffffffffff or
            capture_root in ('0'*64, 'f'*64) or not 1 <= entries <= 1024 or first % 18 or
            first >= entries or count != min(18, entries-first) or flags != 7 or
            matches > 8191 or owner not in (0, 1, 2, 3, 4, 5, 0xffffffff) or
            (matches == 1 and (not 0 < original < 8192 or
                              any(not 0 < value < 8192 and value != 0xffff for value in physical))) or
            (matches != 1 and (any(value != 0xffff for value in physical) or owner != 0xffffffff)) or
            any(raw[368+36*count:1016])):
        raise ValueError('Unsupported Nano recovery-map observation')
    rows = []
    for i in range(count):
        row, offsets, ce, lpn, sequence, tag, winner_row, winner_sequence, winner = struct.unpack_from('<9I', raw, 368+36*i)
        offset, length = offsets & 0xffff, offsets >> 16
        if (not 128 <= row < 8192*128 or ce >= 4 or not length or offset >= 4096 or
                length > 4096-offset or tag > 0xffff):
            raise ValueError('Invalid Nano recovery-map slice')
        if winner != 0xffffffff:
            vb, bank, closed = winner & 0xffff, (winner >> 16) & 255, winner >> 24
            if (not vb < 8192 or bank >= 4 or closed > 1 or
                    not 128 <= winner_row < 8192*128 or not winner_sequence < 0xffffffff):
                raise ValueError('Invalid Nano recovery-map BASE winner')
            current_source = dict(virtual_block=vb, ce=bank, closed=bool(closed),
                                  row=winner_row, sequence=winner_sequence)
        else:
            if winner_row != 0xffffffff or winner_sequence != 0xffffffff:
                raise ValueError('Unresolved Nano recovery-map winner contains coordinates')
            current_source = None
        rows.append(dict(index=first+i, row=row, ce=ce, offset=offset, bytes=length,
                         observed_lpn=lpn, observed_sequence=sequence,
                         observed_metadata_byte8=tag & 255, observed_type=tag >> 8,
                         current_source=current_source))
    return dict(result, format='linnet-n58-recovery-map-observation-v1',
                root_generation=root, boot_generation=boot, running_generation=running,
                source_epoch=epoch, entries=entries, first=first, count=count,
                first_original_virtual=original, first_original_matches=matches,
                first_original_physical=physical, first_original_owner=owner,
                first_logical_group=logical, first_current_virtual=current,
                capture_root_sha256=capture_root, capture_root_generation=capture_generation,
                slices=rows, diagnostic_only=True, write_authority=False)


def observe(session, identity):
    """Bracket every page with the same live healthy Root; never start work."""
    from .nano4_link import storage_state
    from .protocol import Command
    before = storage_state(session, identity)
    if (before['state'] != 1 or before['error'] or not before['startup_confirmed'] or
            before['root_masks'] != 0x707):
        raise ValueError('Select a confirmed healthy native Nano for map inspection')
    first = 0
    header = None
    rows = []
    while True:
        page = decode(session.request(Command.NANO4_RECOVERY_MAP_STATE,
                                      struct.pack('<I', first), timeout=20), identity)
        if (page['root_sha256'] != before['root_sha256'] or
                page['installation_id'] != before['installation_id'] or
                page['source_epoch'] != before['source_epoch'] or
                page['root_generation'] != before['root_generation'] or
                page['boot_generation'] != before['boot_generation'] or
                page['recovery_sha256'] != before['recovery_sha256'] or page['first'] != first):
            raise ValueError('Nano recovery-map observation changed its live owner')
        stable = {key: value for key, value in page.items() if key not in ('first', 'count', 'slices')}
        if header is not None and header != stable:
            raise ValueError('Nano recovery-map observation changed between pages')
        header = stable
        rows.extend(page['slices'])
        first += page['count']
        if first == page['entries']:
            break
    after = storage_state(session, identity)
    if any(after[key] != before[key] for key in
           ('state', 'error', 'startup_confirmed', 'root_masks', 'source_epoch',
            'root_sha256', 'root_generation', 'boot_generation', 'installation_id')):
        raise ValueError('Nano recovery-map owner changed during inspection')
    groups = sorted({row['observed_lpn']//512 for row in rows})
    outliers = [row['index'] for row in rows if
                row['row']//128 != header['first_original_physical'][row['ce']]]
    bad_tags = [row['index'] for row in rows if row['observed_metadata_byte8'] != 255 or
                row['observed_type'] not in (0x40, 0x41) or not row['observed_sequence']]
    return dict(header, slices=rows, observed_logical_groups=groups,
                outside_first_reservation=outliers, invalid_data_tags=bad_tags,
                byte_equality_proved=False, map_replacement_authorized=False)
