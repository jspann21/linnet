"""Generate one NAND-family inventory for native and isolated N58 builds."""
import re
import tomllib
from pathlib import Path


def nand_policy(path):
    nand = tomllib.loads(Path(path).read_text(encoding='utf-8'))
    if nand.get('page_bytes') != 4096 or nand.get('pages_per_block') != 128:
        raise ValueError('Native N58 NAND requires the bounded 4K/128 geometry')
    chips = nand.get('chips')
    candidates = nand.get('boot_backup_research', {}).get('candidate_chip_families')
    if not isinstance(chips, list) or not chips or not isinstance(candidates, list):
        raise ValueError('NAND inventory or separate backup research policy is missing')
    seen, rows = set(), []
    for chip in chips:
        prefix = chip.get('id_prefix', '')
        if (not isinstance(prefix, str) or not re.fullmatch('[0-9A-F]{8}', prefix) or prefix in seen or
                type(chip.get('blocks')) is not int or chip['blocks'] not in (4096, 8192) or
                type(chip.get('spare_bytes')) is not int or chip['spare_bytes'] not in (128, 218)):
            raise ValueError('Invalid, duplicate or unsupported native NAND-family record')
        seen.add(prefix)
        chip_id = int.from_bytes(bytes.fromhex(prefix), 'little')
        rows.append('{' + f'0x{chip_id:08x}u,{chip["blocks"]},{chip["spare_bytes"]},' +
                    ('true' if prefix in candidates else 'false') + '}')
    if (any(not isinstance(prefix, str) or prefix not in seen for prefix in candidates) or
            len(set(candidates)) != len(candidates)):
        raise ValueError('Backup research policy references an unknown or duplicate NAND family')
    header = ('struct ln_n58_nand_profile {uint32_t id;unsigned blocks,spare;bool backup_candidate;};\n'
              'static const struct ln_n58_nand_profile ln_n58_nand_profiles[]={' + ','.join(rows) + '};\n')
    return header, candidates
