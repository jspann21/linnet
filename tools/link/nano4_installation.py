"""Pure prebuilt Nano installation-descriptor binding; no device/file writes.

The code identity, runtime/Apple hashes and policy stay pinned. An installation
id is generated per installation, independently of unit serial/capacity/maps.
This format is not authentication, native admission or permission to install.
"""
import hashlib
import struct
import zlib

SIZE = 256
MAGIC = b'LN58INS1'


def inspect(data, *, require_bound=True):
    if (type(require_bound) is not bool or not isinstance(data, bytes) or len(data) != SIZE or data[:8] != MAGIC or
            struct.unpack_from('<2I', data, 8) != (1, SIZE) or
            struct.unpack_from('<3I', data, 20) != (3, 1285, 1) or
            data[160:252] != bytes([255]) * 92 or
            zlib.crc32(data[:252]) != struct.unpack_from('<I', data, 252)[0]):
        raise ValueError('Invalid Nano installation descriptor')
    flags = struct.unpack_from('<I', data, 16)[0]
    identity = data[32:64]
    fields = [data[at:at + 32] for at in (64, 96, 128)]
    if (flags & ~1 or identity == bytes([255]) * 32 or
            (require_bound and identity == bytes(32)) or
            any(value in (bytes(32), bytes([255]) * 32) for value in fields)):
        raise ValueError('Unbound or unsupported Nano installation descriptor')
    return dict(format='linnet-n58-installation-v1', development=bool(flags & 1),
                bound=identity != bytes(32), installation_id=identity.hex(),
                boot_build=fields[0].hex(), boot_sha256=fields[1].hex(),
                apple_sha256=fields[2].hex(), sha256=hashlib.sha256(data).hexdigest())


def template(boot_build, boot_sha256, apple_sha256, *, development=True):
    if type(development) is not bool:
        raise ValueError('Installation policy must be explicit')
    values = [boot_build, boot_sha256, apple_sha256]
    if any(not isinstance(value, bytes) or len(value) != 32 for value in values):
        raise ValueError('Installation identities must contain 32 bytes each')
    data = bytearray(bytes([255]) * SIZE)
    data[:8] = MAGIC
    struct.pack_into('<6I', data, 8, 1, SIZE, int(development), 3, 1285, 1)
    data[32:64] = bytes(32)
    for at, value in zip((64, 96, 128), values):
        data[at:at + 32] = value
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
        raise ValueError('The installation identity is immutable')
    result = bytearray(data)
    result[32:64] = installation_id
    struct.pack_into('<I', result, 252, zlib.crc32(result[:252]))
    result = bytes(result)
    inspect(result)
    return result
