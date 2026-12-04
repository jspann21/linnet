"""Private immutable recovery-R binding. Offline record validation.

INS1 identifies a compact development runtime. INS2 explicitly identifies one
complete standard LNOS recovery image, fixed for an installation and WAL ABI.
The recovery-only role does not prove its implementation or authorize writes.
"""
import hashlib
import struct
import zlib

SIZE = 256
MAGIC = b'LN58INS2'


def inspect(data, *, require_bound=True):
    if (type(require_bound) is not bool or not isinstance(data, bytes) or len(data) != SIZE or
            data[:8] != MAGIC or struct.unpack_from('<2I', data, 8) != (2, SIZE) or
            struct.unpack_from('<3I', data, 20) != (4, 1285, 1) or
            data[188:252] != bytes([255]) * 64 or
            zlib.crc32(data[:252]) != struct.unpack_from('<I', data, 252)[0]):
        raise ValueError('Invalid private recovery installation descriptor')
    flags = struct.unpack_from('<I', data, 16)[0]
    installation_id, build, digest, apple = [data[at:at + 32] for at in (32, 64, 96, 128)]
    abi, pins, length, load, entry, resident, role = struct.unpack_from('<7I', data, 160)
    if (flags & ~1 or installation_id == bytes([255]) * 32 or
            (require_bound and installation_id == bytes(32)) or
            any(v in (bytes(32), bytes([255]) * 32) for v in (build, digest, apple)) or
            abi != 1 or pins != 1 or not 132 <= length <= 0x100080 or load != 0x08000000 or
            entry & 3 or not load <= entry <= load + length - 132 or
            resident != 0x100000 or role != 1):
        raise ValueError('Unbound or unsupported private recovery installation')
    return dict(format='linnet-n58-recovery-installation-v2', development=bool(flags & 1),
                bound=installation_id != bytes(32), installation_id=installation_id.hex(),
                recovery_build=build.hex(), recovery_sha256=digest.hex(), apple_sha256=apple.hex(),
                recovery_bytes=length, entry_address=entry, wal_abi=abi, pin_policy=pins,
                root_schema=4, role='recovery-only', sha256=hashlib.sha256(data).hexdigest())


def template(recovery_build, recovery_sha256, apple_sha256, recovery_bytes,
             entry_address=0x08000000, *, development=True):
    if (type(development) is not bool or type(recovery_bytes) is not int or
            type(entry_address) is not int or not 0 <= recovery_bytes <= 0xffffffff or
            not 0 <= entry_address <= 0xffffffff or
            any(not isinstance(v, bytes) or len(v) != 32 for v in
                (recovery_build, recovery_sha256, apple_sha256))):
        raise ValueError('Explicit recovery identities, size and entry are required')
    data = bytearray(bytes([255]) * SIZE)
    data[:8] = MAGIC
    struct.pack_into('<6I', data, 8, 2, SIZE, int(development), 4, 1285, 1)
    data[32:64] = bytes(32)
    for at, value in zip((64, 96, 128), (recovery_build, recovery_sha256, apple_sha256)):
        data[at:at + 32] = value
    struct.pack_into('<7I', data, 160, 1, 1, recovery_bytes, 0x08000000, entry_address, 0x100000, 1)
    struct.pack_into('<I', data, 252, zlib.crc32(data[:252]))
    result = bytes(data)
    inspect(result, require_bound=False)
    return result


def bind(data, installation_id):
    current = inspect(data, require_bound=False)
    if (not isinstance(installation_id, bytes) or len(installation_id) != 32 or
            installation_id in (bytes(32), bytes([255]) * 32)):
        raise ValueError('A nonempty installation identity is required')
    if current['bound'] and current['installation_id'] != installation_id.hex():
        raise ValueError('The recovery installation identity is immutable')
    result = bytearray(data)
    result[32:64] = installation_id
    struct.pack_into('<I', result, 252, zlib.crc32(result[:252]))
    result = bytes(result)
    inspect(result)
    return result


def validate_image(data, image):
    """Check exact bytes/header, not that this build implements recovery."""
    from tools.inspect.image import inspect as inspect_image
    selected = inspect(data)
    if (not isinstance(image, bytes) or len(image) != selected['recovery_bytes'] or
            hashlib.sha256(image).hexdigest() != selected['recovery_sha256']):
        raise ValueError('Recovery image differs from the installed binding')
    info = inspect_image(image)
    if (info['target_id'] != 'nano4g-n58s' or info['profile'] != 'release' or
            info['load_address'] != 0x08000000 or
            info['entry_address'] != selected['entry_address'] or
            info['payload_bytes'] > 0x100000 or info['build_id'] != selected['recovery_build']):
        raise ValueError('Recovery image header differs from the installed policy')
    return info
