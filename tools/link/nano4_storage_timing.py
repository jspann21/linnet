"""Decode the installed Nano's fixed, read-only cumulative storage counters."""
import struct
import zlib


def _frame(raw, magic):
    if (not isinstance(raw, bytes) or len(raw) != 96 or raw[:4] != magic or
            struct.unpack_from('<I', raw, 4)[0] != 96 or
            struct.unpack_from('<I', raw, 92)[0] != zlib.crc32(raw[:92])):
        raise ValueError('Invalid Nano storage timing observation')


def transport(raw):
    _frame(raw, b'N4W1')
    if any(raw[84:92]):
        raise ValueError('Unsupported Nano transport timing fields')
    names = ('write_commands', 'fua_commands', 'write_bytes', 'largest_write_bytes',
             'writes_le_4KiB', 'writes_le_32KiB', 'writes_le_64KiB',
             'writes_le_128KiB', 'writes_over_128KiB', 'write_runs',
             'largest_run_bytes', 'receive_us', 'write_us', 'flush_us',
             'flushes', 'ram_receives', 'ram_bytes', 'ram_receive_us', 'ram_crc32')
    return dict(zip(names, struct.unpack_from('<19I', raw, 8)))


def write_detail(raw):
    _frame(raw, b'N4A1')
    names = ('nand_program', 'blank_read', 'verify_read', 'other_read', 'sha256',
             'page_encode', 'page_decode', 'program_profile', 'witness_compare', 'witness_save')
    result = {name: dict(zip(('calls', 'total_us'), struct.unpack_from('<2I', raw, 8 + 8*i)))
              for i, name in enumerate(names)}
    result['sha256_bytes'] = struct.unpack_from('<I', raw, 88)[0]
    return result
