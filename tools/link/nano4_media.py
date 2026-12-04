"""Native media-window observations; diagnostic budgets never authorize NAND."""
import struct
import zlib


def decode(raw, *, expected_build=None, expected_installation=None, expected_generation=None):
    if (not isinstance(raw, bytes) or len(raw) != 256 or raw[:8] != b'LNN4MCS1' or
            struct.unpack_from('<2I', raw, 8) != (1, 256) or
            zlib.crc32(raw[:252]) != struct.unpack_from('<I', raw, 252)[0] or
            any(raw[212:220]) or any(raw[244:252])):
        raise ValueError('Invalid Nano media-window observation')
    build = raw[16:48].hex()
    installation = raw[48:80].hex()
    root_sha = raw[80:112].hex()
    root_generation, = struct.unpack_from('<Q', raw, 112)
    (boot, running, epoch, phase, error, flags, pages, heads, committed,
     consumed, units) = struct.unpack_from('<11I', raw, 120)
    nonce = raw[164:196].hex()
    result, goal, scanned, reads = struct.unpack_from('<4I', raw, 196)
    reserves, pins, eligible, base_bytes, parts, free_groups = struct.unpack_from('<6I', raw, 220)
    identity = lambda value: value not in ('0'*64, 'f'*64)
    if (not identity(build) or not identity(installation) or flags & ~0x3fff or
            not 0 < running < 0xffffffff or not 0 < epoch < 0xffffffff or phase > 53 or
            units > 80 or eligible > units or committed > consumed or consumed > units*128 or
            pages > units*128-consumed or heads > 127 or scanned > 80*128 or
            reserves > 20 or pins > 20 or free_groups > 20 or parts > 64 or base_bytes > 251648):
        raise ValueError('Unsupported Nano media-window state')
    if flags & 4:
        if not identity(root_sha) or not 0 < root_generation < 0xffffffffffffffff or boot < running:
            raise ValueError('Invalid Nano media Root identity')
    elif root_generation or boot or root_sha != '0'*64:
        raise ValueError('Unselected Nano media Root contains an identity')
    if flags & 1 and (flags & 0x6d != 0x6d or flags & 2 or phase != 37 or error):
        raise ValueError('Invalid Nano media readiness claim')
    if flags & 128:
        if flags & 0xfd != 0xfd or not units or not 516 <= base_bytes <= 251648 or not parts or flags & 2:
            raise ValueError('Invalid Nano media budget claim')
    elif pages or heads:
        raise ValueError('Busy Nano media owner advertised a writable budget')
    if result > 4 or goal > 4096:
        raise ValueError('Unsupported Nano media maintenance result')
    job_flags = flags & 0x700
    if not flags & 0x800:
        if job_flags or result or goal or nonce != '0'*64:
            raise ValueError('Nano advertised unsupported media maintenance')
    elif job_flags not in (0, 0x100, 0x200, 0x400) or nonce == 'f'*64:
        raise ValueError('Invalid Nano media maintenance lifetime')
    elif job_flags:
        if nonce == '0'*64 or not (0 < goal <= 2048 or goal==0 and flags & 0x1000) or (
                job_flags == 0x100 and (result != 1 or flags & 129) or
                job_flags == 0x200 and result != 2 or
                job_flags == 0x400 and result not in (3, 4)):
            raise ValueError('Inconsistent Nano media maintenance result')
    elif result or goal or nonce != '0'*64:
        raise ValueError('Idle Nano media observation contains a job')
    if expected_build is not None and build != expected_build:
        raise ValueError('Nano media observation belongs to another build')
    if expected_installation is not None and installation != expected_installation:
        raise ValueError('Nano media observation belongs to another installation')
    if expected_generation is not None and running != expected_generation:
        raise ValueError('Nano media observation belongs to another boot')
    return dict(format='linnet-n58-media-window-observation-v1', build_id=build,
                installation_id=installation, root_sha256=root_sha, root_generation=root_generation,
                boot_generation=boot, running_generation=running, source_epoch=epoch,
                phase=phase, error=error, flags=flags, ready=bool(flags & 1),
                unsafe=bool(flags & 2), budget_valid=bool(flags & 128),
                data_page_commits=pages, head_page_commits=heads,
                committed_pages=committed, consumed_pages=consumed, data_units=units,
                eligible_units=eligible, merge_reserve_groups=reserves, merge_pin_groups=pins,
                base_bytes=base_bytes, snapshot_parts=parts, free_legacy_groups=free_groups,
                reclaim_fault_supported=bool(flags & 0x2000), maintenance_supported=bool(flags & 0x800), full_drain_supported=bool(flags & 0x1000), maintenance_nonce=nonce,
                maintenance_result=result, maintenance_goal=goal, scanned_pages=scanned,
                recovery_reads=reads, diagnostic_only=True, write_authority=False)


def begin_request(observation, goal, nonce):
    """Bind one maintenance request to a fresh read-only owner observation."""
    if (not observation.get('maintenance_supported') or not observation.get('ready') or
            not observation.get('budget_valid') or observation.get('unsafe') or
            type(goal) is not int or not (0 < goal <= 2048 or goal==0 and observation.get('full_drain_supported')) or
            not isinstance(nonce, bytes) or len(nonce) != 32 or nonce in (bytes(32), b'\xff'*32)):
        raise ValueError('Select an idle native owner, bounded page goal and fresh nonce')
    wire = bytearray(256); wire[:8] = b'LNN4MCB1'
    struct.pack_into('<2I', wire, 8, 1, 256)
    for offset, key in ((16, 'build_id'), (48, 'installation_id'), (80, 'root_sha256')):
        value = bytes.fromhex(observation[key])
        if len(value) != 32 or value in (bytes(32), b'\xff'*32):
            raise ValueError('Invalid native maintenance identity')
        wire[offset:offset+32] = value
    struct.pack_into('<Q4I', wire, 112, observation['root_generation'],
                     observation['boot_generation'], observation['running_generation'],
                     observation['source_epoch'], goal)
    wire[136:168] = nonce
    struct.pack_into('<I', wire, 252, zlib.crc32(wire[:252]))
    return bytes(wire)


def state(session, identity):
    from .protocol import Command
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'os' or
            not getattr(session.transport, 'native_storage', False)):
        raise ValueError('Select the running native Nano')
    return decode(session.request(Command.NANO4_MEDIA_STATE),
                  expected_build=identity['build_id'], expected_generation=identity['generation'])
