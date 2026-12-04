"""Nano 4G BootROM chunk encoding; no transport or flash-writing operations.

The ROM consumes three 512-byte chunks per physical page, each preceded by
26 parity bytes. This shortened binary BCH(8191,7983), t=16 code uses GF(2^13)
with primitive polynomial x^13+x^4+x^3+x+1. The generator is the product of
the minimal polynomials containing roots alpha^1 through alpha^32.
"""

BOOT_DATA_BYTES = 512
BOOT_ECC_BYTES = 26
BOOT_CHUNKS = 3
BOOT_PAGE_DATA_BYTES = BOOT_DATA_BYTES * BOOT_CHUNKS
_GENERATOR = 0x1CBBE3F0DBEC563B5FB20FF07F7AA45FF026FB378A601CDD0FDD1


def boot_ecc(data):
    if len(data) != BOOT_DATA_BYTES:
        raise ValueError('A Nano BootROM BCH chunk contains exactly 512 data bytes')
    remainder = int.from_bytes(data, 'big') << (BOOT_ECC_BYTES * 8)
    while remainder.bit_length() > BOOT_ECC_BYTES * 8:
        remainder ^= _GENERATOR << (remainder.bit_length() - 1 - BOOT_ECC_BYTES * 8)
    return remainder.to_bytes(BOOT_ECC_BYTES, 'big')


def encode_boot_block(image, *, page_bytes, spare_bytes, pages_per_block):
    """Prepare one complete boot block for a separately qualified writer.

    Geometry must come from hardware admission. This function cannot infer it
    from a product order number, USB disk capacity, or a physical unit's serial.
    """
    if (type(page_bytes) is not int or type(spare_bytes) is not int or
            page_bytes not in (2048, 4096, 8192) or not 0 <= spare_bytes <= 1024):
        raise ValueError('Unsupported raw NAND page bounds')
    if type(pages_per_block) is not int or pages_per_block not in (128, 256):
        raise ValueError('Unsupported raw NAND block bounds')
    if not image or len(image) > min(pages_per_block * BOOT_PAGE_DATA_BYTES, 0x600 + 0x24c00):
        raise ValueError('Boot image exceeds the bounded investigation window')
    stride = page_bytes + spare_bytes
    if stride < BOOT_CHUNKS * (BOOT_DATA_BYTES + BOOT_ECC_BYTES):
        raise ValueError('Raw NAND page cannot contain the BootROM chunks')
    # The original Apple block and the published installer fill the complete
    # ROM-visible tail with zero data. Unused physical columns remain erased.
    logical_block = image.ljust(pages_per_block * BOOT_PAGE_DATA_BYTES, b'\0')
    pages = []
    for offset in range(0, len(logical_block), BOOT_PAGE_DATA_BYTES):
        logical = logical_block[offset:offset + BOOT_PAGE_DATA_BYTES]
        encoded = b''.join(boot_ecc(logical[n:n + BOOT_DATA_BYTES]) + logical[n:n + BOOT_DATA_BYTES]
                           for n in range(0, BOOT_PAGE_DATA_BYTES, BOOT_DATA_BYTES))
        pages.append(encoded.ljust(stride, b'\xff'))
    return b''.join(pages)
