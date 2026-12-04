"""Typed observation of the installed OS's exclusive recovery-file job."""
import struct
import zlib


def decode(raw, identity):
    if (not isinstance(raw, bytes) or len(raw) != 512 or raw[:8] != b'LNN4RLC1' or
            struct.unpack_from('<2I', raw, 8) != (1, 512) or
            struct.unpack_from('<I', raw, 508)[0] != zlib.crc32(raw[:508]) or any(raw[500:508])):
        raise ValueError('Invalid Nano recovery-file repair observation')
    state, phase, error, epoch, boot, running, flags, verified, destination, count, metadata, source = struct.unpack_from('<12I', raw, 16)
    fields = ('installation_id', 'build_id', 'initial_root_sha256', 'root_sha256', 'nonce',
              'plan_sha256', 'map_sha256', 'result_root_sha256', 'recovery_sha256')
    result = {name: raw[64+32*i:96+32*i].hex() for i, name in enumerate(fields)}
    size, = struct.unpack_from('<I', raw, 352)
    free = list(struct.unpack_from('<3I', raw, 484))
    budget, = struct.unpack_from('<I', raw, 496)
    # Full recovery retires the current Root, then scans older records before
    # finding the latest one. A nonzero digest alone does not make that partial
    # scan current: it can still expose a Boot older than the running OS.
    # Both forms are progress only; neither can authorize continuation/restart.
    context_present = result['root_sha256'] != '0'*64
    recovering = (not context_present and state in (1,3,5) and
                  phase in (1,6,7,9,12,14,16,17,18,20) and not boot and not size and
                  result['recovery_sha256'] == '0'*64)
    provisional = (context_present and state in (1,3) and
                   phase in (1,6,7,9,12,14,17,18,20) and 0 < boot < running and
                   not budget and free == [0,0,0])
    context_available = context_present and not provisional
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'os' or
            result['build_id'] != identity.get('build_id') or running != identity.get('generation') or
            not 0 < running < 0xffffffff or not 0 < epoch < 0xffffffff or
            (not recovering and not provisional and not running <= boot < 0xffffffff) or
            state > 5 or phase > 20 or flags & ~3 or budget > 1 or metadata > 32 or count > 512 or
            (not recovering and not 132 <= size <= 0x200000) or
            verified > (0x200000 if recovering else size) or any(n > 126 for n in free) or
            any(raw[356+4*metadata:484]) or
            any(result[name] in ('0'*64, 'f'*64) for name in
                ('installation_id', 'build_id')) or
            (not recovering and any(result[name] in ('0'*64, 'f'*64) for name in
                                    ('root_sha256','recovery_sha256'))) or
            (state and any(result[name] in ('0'*64, 'f'*64) for name in
                           ('nonce','initial_root_sha256'))) or
            (state == 2 and (phase != 5 or not count or not metadata or
                            result['plan_sha256'] in ('0'*64, 'f'*64))) or
            (state == 4 and (phase != 15 or error or flags & 1 or
                            result['result_root_sha256'] != result['root_sha256'])) or
            (state == 5 and not error and not flags & 1)):
        raise ValueError('Unsupported Nano recovery-file repair state')
    pages = list(struct.unpack_from('<'+str(metadata)+'I', raw, 356))
    if len(set(pages)) != len(pages):
        raise ValueError('Duplicate Nano recovery-file metadata page')
    return dict(result, state=state, phase=phase, error=error, source_epoch=epoch,
                boot_generation=boot, running_generation=running, unsafe=bool(flags & 1),
                map_only=bool(flags & 2), verified_bytes=verified, destination_cluster=destination,
                source_cluster=source, clusters=count, metadata_pages=pages, recovery_bytes=size,
                free_root_pages=free, publication_budget_available=bool(budget),
                native_context_available=context_available)


def observe(session, identity):
    from .protocol import Command
    raw = session.request(Command.NANO4_RELOCATION_STATE, timeout=20)
    try:
        return decode(raw, identity)
    except ValueError as error:
        error.observation_hex = raw.hex()
        raise
