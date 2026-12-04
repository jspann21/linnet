"""Original shortened binary BCH decoder for Nano filesystem page reads.

GF(2^13), primitive polynomial 0x201b; parity formats are the independently
verified Nano BCH generators. Berlekamp-Massey and a bounded Chien search
locate at most t bit errors. Exact re-encoding is required after correction.
No transport, writes, unit keys or external implementation dependencies.
"""
from functools import lru_cache

from tools.link.nano4_image import _GENERATOR

_GENERATORS = {13: 0x115F914E07B0C138741C5C4FB23, 26: _GENERATOR}


@lru_cache(maxsize=1)
def _field():
    power, logarithm, value = [], [-1] * 8192, 1
    for exponent in range(8191):
        if logarithm[value] != -1:
            raise ValueError('The BCH field polynomial does not have the required period')
        power.append(value)
        logarithm[value] = exponent
        value <<= 1
        if value & 8192:
            value ^= 0x201b
    if value != 1:
        raise ValueError('The BCH field did not close')
    return power * 2, logarithm


def _remainder(payload, parity_bytes):
    value = int.from_bytes(payload, 'big') << (parity_bytes * 8)
    generator = _GENERATORS[parity_bytes]
    while value.bit_length() > parity_bytes * 8:
        value ^= generator << (value.bit_length() - parity_bytes * 8 - 1)
    return value


def correct_codeword(payload, parity):
    """Return corrected payload/parity and LSB polynomial bit positions."""
    size = len(parity)
    if size not in _GENERATORS or len(payload) not in (512, 522):
        raise ValueError('Unsupported shortened BCH codeword bounds')
    residual = _remainder(payload, size) ^ int.from_bytes(parity, 'big')
    if not residual:
        return payload, parity, []
    power, logarithm = _field()
    def multiply(a, b):
        return power[logarithm[a] + logarithm[b]] if a and b else 0
    def divide(a, b):
        if not b:
            raise ValueError('Singular BCH discrepancy')
        return power[logarithm[a] + 8191 - logarithm[b]] if a else 0
    limit = 8 if size == 13 else 16
    exponents = [p for p in range(size * 8) if residual & (1 << p)]
    syndrome = []
    for root in range(1, 2 * limit + 1):
        value = 0
        for p in exponents:
            value ^= power[(p * root) % 8191]
        syndrome.append(value)
    locator, previous = [1] + [0] * (2 * limit), [1] + [0] * (2 * limit)
    degree, distance, discrepancy = 0, 1, 1
    for n in range(2 * limit):
        delta = syndrome[n]
        for i in range(1, degree + 1):
            delta ^= multiply(locator[i], syndrome[n - i])
        if not delta:
            distance += 1
            continue
        saved = locator[:]
        factor = divide(delta, discrepancy)
        for i in range(2 * limit + 1 - distance):
            locator[i + distance] ^= multiply(factor, previous[i])
        if 2 * degree <= n:
            degree, previous, discrepancy, distance = n + 1 - degree, saved, delta, 1
        else:
            distance += 1
    if not 0 < degree <= limit:
        raise ValueError('BCH error count exceeds the admitted correction bound')
    locations = []
    count = (len(payload) + size) * 8
    for position in range(count):
        x = power[(8191 - position) % 8191]
        value = locator[degree]
        for i in range(degree - 1, -1, -1):
            value = multiply(value, x) ^ locator[i]
        if value == 0:
            locations.append(position)
    if len(locations) != degree:
        raise ValueError('BCH locator does not have the required bounded roots')
    value = int.from_bytes(payload + parity, 'big')
    for position in locations:
        value ^= 1 << position
    fixed = value.to_bytes(len(payload) + size, 'big')
    corrected_payload, corrected_parity = fixed[:-size], fixed[-size:]
    if _remainder(corrected_payload, size) != int.from_bytes(corrected_parity, 'big'):
        raise ValueError('BCH correction failed exact re-encoding')
    return corrected_payload, corrected_parity, locations


def repair_page(raw, parity_bytes):
    if parity_bytes not in _GENERATORS or len(raw) < 10 + 8 * (512 + parity_bytes):
        raise ValueError('Unsupported filesystem page bounds')
    metadata, repaired, corrections = raw[:10], bytearray(raw), []
    for sector in range(8):
        offset = 10 + sector * (512 + parity_bytes)
        parity = raw[offset:offset + parity_bytes]
        data = raw[offset + parity_bytes:offset + parity_bytes + 512]
        fixed, fixed_parity, positions = correct_codeword(data + (metadata if sector == 0 else b''), parity)
        if sector == 0:
            metadata = fixed[512:]
            repaired[:10] = metadata
        repaired[offset:offset + parity_bytes] = fixed_parity
        repaired[offset + parity_bytes:offset + parity_bytes + 512] = fixed[:512]
        corrections.append(positions)
    return bytes(repaired), corrections


def decode_page(raw, parity_bytes):
    repaired, corrections = repair_page(raw, parity_bytes)
    sectors = [repaired[10 + n * (512 + parity_bytes) + parity_bytes:
                        10 + (n + 1) * (512 + parity_bytes)] for n in range(8)]
    return b''.join(sectors), repaired[:10], corrections
