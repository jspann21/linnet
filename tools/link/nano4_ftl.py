"""Capture Nano Whimory control metadata through the read-only Windows monitor.

This is an investigation of filesystem translation metadata, not a mounted
block device or installation policy. Control capture reads only control pages;
the optional block scan checks media-page ECC on-device and returns metadata
and CRCs without transferring payloads. Neither operation programs or erases
NAND. Format facts: the target's storage notes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import secrets

from tools.link.nano4_dfu import _read
from tools.link.nano4_monitor import _runtime_artifacts, _output, connect, raw_page
from tools.link.nano4_vfl import context, decode_page, one_way_pool


def page_metadata(device, bank, row, spare):
    if (any(type(n) is not int for n in (bank, row, spare)) or
            not 0 <= bank < 4 or not 0 <= row < 0x100000 or spare not in (128, 218)):
        raise ValueError('Invalid metadata address or physical spare size')
    raw = device.control(0xc0, 0x80, value=row & 0xffff,
                         index=bank | (8 if spare == 218 else 0) | ((row >> 16) << 4),
                         length=64, timeout_ms=10000)
    if raw[:8] != b'LNN4NMD1':
        raise RuntimeError('Unexpected native NAND metadata response')
    status, hardware, parity, physical_spare = struct.unpack_from('<4I', raw, 8)
    crc, actual_bank, actual_row = struct.unpack_from('<3I', raw, 36)
    if (hardware != 1 or status not in (1, 2, 3) or
            (actual_bank, actual_row, physical_spare) != (bank, row, spare) or
            (status == 1 and (parity not in (13, 26) or 10 + 8 * (512 + parity) > 4096 + spare))):
        raise RuntimeError(f'Native NAND metadata admission failed: status {status}, hardware {hardware}')
    return dict(status=status, parity_bytes=parity, crc32=f'{crc:08x}',
                metadata=raw[24:34].hex(), bank=bank, row=row,
                erased=status == 2, exact_parity=status == 1)


def ram_session(device, token, *, claim=False):
    if type(token) is not int or not 0 < token <= 0xffffffff:
        raise ValueError('Invalid RAM session token')
    raw = device.control(0xc0, 0x81 if claim else 0x82,
                         value=token & 0xffff, index=token >> 16, length=64)
    if raw[:8] != b'LNN4SES1' or struct.unpack_from('<2I', raw, 8) != (1, token):
        raise RuntimeError('The RAM runtime session changed; refresh the translation scan')


def corrected_metadata(device, bank, row, spare, parity):
    if (any(type(n) is not int for n in (bank, row, spare, parity)) or
            not 0 <= bank < 4 or not 0 <= row < 0x100000 or spare not in (128, 218) or
            parity not in (13, 26) or 10 + 8 * (512 + parity) > 4096 + spare):
        raise ValueError('Invalid corrected metadata address or parity geometry')
    raw = device.control(0xc0, 0x83, value=row & 0xffff,
        index=bank | (8 if spare == 218 else 0) | (4 if parity == 26 else 0) | ((row >> 16) << 4),
        length=64, timeout_ms=10000)
    if raw[:8] != b'LNN4NMC1':
        raise RuntimeError('Unexpected corrected NAND metadata response')
    status, hardware, actual_parity, actual_spare = struct.unpack_from('<4I', raw, 8)
    crc, actual_bank, actual_row, total, canonical = struct.unpack_from('<5I', raw, 36)
    counts = list(raw[56:64])
    if (hardware != 1 or status not in (1, 2, 3) or
            (actual_bank, actual_row, actual_spare) != (bank, row, spare) or
            (status == 1 and (actual_parity != parity or total != sum(counts) or
                             any(n > (8 if parity == 13 else 16) for n in counts)))):
        raise RuntimeError(f'Native correction admission failed: status {status}, hardware {hardware}')
    return dict(status=status, parity_bytes=actual_parity, crc32=f'{crc:08x}',
                canonical_crc32=f'{canonical:08x}', metadata=raw[24:34].hex(),
                bank=bank, row=row, erased=status == 2, exact_parity=status == 1,
                corrected_bits=total, corrected_bits_by_codeword=counts,
                native_correction_verified=status == 1)


def checked_native_metadata(device, bank, row, spare, parity, *, correct=False):
    def read():
        return (corrected_metadata(device, bank, row, spare, parity) if correct else
                page_metadata(device, bank, row, spare))
    first, second = read(), read()
    if correct:
        keys = ('status', 'parity_bytes', 'canonical_crc32', 'metadata', 'erased')
        if any(first[k] != second[k] for k in keys):
            raise RuntimeError(f'Independent corrected metadata differs: bank {bank}, row {row}')
        first['raw_reads_identical'] = first['crc32'] == second['crc32']
        first['maximum_corrected_bits'] = max(first['corrected_bits'], second['corrected_bits'])
        first['independent_correction_counts'] = second['corrected_bits_by_codeword']
    elif first != second:
        raise RuntimeError(f'Independent native metadata reads differ: bank {bank}, row {row}')
    first['independent_decoded_reads_match'] = True
    return first


def inspect(directory, vfl_directory, output):
    report, _ = _runtime_artifacts(directory)
    source = _output(vfl_directory)
    manifest = source / 'manifest.json'
    if manifest.is_symlink() or not 1 <= manifest.stat().st_size <= 8 * 1024 * 1024:
        raise ValueError('Invalid VSVFL capture manifest')
    saved = json.loads(manifest.read_text(encoding='utf-8'))
    banks = saved.get('banks', [])
    if (saved.get('format') != 'linnet-n58-vsvfl-inspection-v1' or
            saved.get('phase') != 'captured' or
            [b['bank'] for b in banks] not in ([0, 1], [0, 1, 2, 3]) or
            any(b['geometry'] != banks[0]['geometry'] for b in banks)):
        raise ValueError('A complete identical-chip VSVFL capture is required')
    geometry = banks[0]['geometry']
    ppb, blocks = geometry['pages_per_block'], geometry['blocks']
    stride = geometry['page_bytes'] + geometry['spare_bytes']
    if geometry['page_bytes'] != 4096 or ppb != 128 or stride > 4352:
        raise ValueError('Unsupported control-page capture geometry')
    root = _output(output)
    root.mkdir(exist_ok=False)
    result = dict(format='linnet-n58-ftl-metadata-v1', phase='selected',
                  persistent_writes=False, user_data_pages_read=False,
                  filesystem_mount_qualified=False, installation_authorized=False,
                  source_vfl_manifest_sha256=hashlib.sha256(manifest.read_bytes()).hexdigest(),
                  vfl_contexts=[], control_blocks=[], captures=[])
    def save():
        (root / 'manifest.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        device, result['identity'] = connect(report['build_id'])
        with device:
            ids = device.control(0xc0, 0x58, length=64, timeout_ms=10000)
            if ids != device.control(0xc0, 0x58, length=64, timeout_ms=10000):
                raise RuntimeError('NAND identity changed between reads')
            for bank in range(4):
                status = struct.unpack_from('<I', ids, bank * 16)[0]
                chip = ids[bank * 16 + 4:bank * 16 + 16]
                expected = bytes.fromhex(banks[bank]['chip_id']) if bank < len(banks) else b'\xff' * 12
                if status or chip != expected:
                    raise ValueError('Live NAND population differs from the VSVFL capture')
            contexts = []
            def capture(bank, row):
                raw = raw_page(device, bank, row)
                if raw != raw_page(device, bank, row):
                    raise RuntimeError(f'Independent metadata reads differ: bank {bank}, row {row}')
                filename = f'bank-{bank}-row-{row:06x}.bin'
                (root / filename).write_bytes(raw)
                result['captures'].append(dict(bank=bank, row=row, file=filename,
                    sha256=hashlib.sha256(raw).hexdigest(), independent_reads_match=True))
                return raw
            for b in banks:
                latest = b['latest_context']
                row = latest['block'] * ppb + latest['page']
                filename = f'bank-{b["bank"]}-row-{row:06x}.bin'
                matches = [c for c in saved['captures'] if c['file'] == filename]
                if len(matches) != 1:
                    raise ValueError('VSVFL context capture is missing or ambiguous')
                previous = _read(source / filename, 4352, matches[0]['sha256'])
                raw = capture(b['bank'], row)
                if raw != previous:
                    raise RuntimeError('Live VSVFL context differs; collect a fresh VSVFL inspection')
                parsed = context(raw, blocks=blocks, pages_per_block=ppb, row=row)
                if parsed['ways'] != 1 or parsed['vendor_type'] != '00010001':
                    raise ValueError('Only the documented one-way VSVFL mapping is admitted here')
                data, _, _ = decode_page(raw)
                control = struct.unpack_from('<3H', data, 0x69a)
                pool = parsed['pool_start']
                mapping = struct.unpack_from('<820H', data, 0x26)[:min(blocks - pool, 820)]
                remaps, bad = one_way_pool(data, blocks=blocks, usable=parsed['usable_blocks'], pool=pool)
                contexts.append(dict(parsed, control_blocks=list(control), pool_mapping=mapping,
                                     remaps=remaps, bad_blocks=bad))
                result['vfl_contexts'].append(dict(bank=b['bank'], row=row,
                    context_sha256=parsed['context_sha256'], usn=parsed['usn'], control_blocks=list(control)))
            # VSVFL's update count increases; banks may retain older triplets.
            newest = max(c['usn'] for c in contexts)
            peers = [c for c in contexts if c['usn'] == newest]
            control = peers[0]['control_blocks']
            if (any(c['control_blocks'] != control for c in peers) or len(set(control)) != 3 or
                    any(not 0 < b < min(c['usable_blocks'] for c in contexts) for b in control)):
                raise ValueError('Newest VSVFL control-block selection is ambiguous or out of bounds')
            result['selected_vfl_usn'] = newest
            save()
            for block in control:
                entry = dict(virtual_block=block, pages=[], first_erased_vpage=None)
                result['control_blocks'].append(entry)
                print(f'Capturing FTL control block {block}', flush=True)
                for vpage in range(ppb * len(banks)):
                    bank, page = vpage % len(banks), vpage // len(banks)
                    mapping = contexts[bank]['pool_mapping']
                    slots = [i for i, value in enumerate(mapping) if value == block]
                    if len(slots) > 1:
                        raise ValueError('Ambiguous VSVFL remap for control block')
                    physical = contexts[bank]['pool_start'] + slots[0] if slots else block
                    if physical in contexts[bank]['bad_blocks']:
                        raise ValueError('FTL control destination has a bad-slot or remap-chain conflict')
                    raw = capture(bank, physical * ppb + page)
                    if raw[:stride] == b'\xff' * stride:
                        entry['first_erased_vpage'] = vpage
                        break
                    data, meta, parity = decode_page(raw)
                    if parity != contexts[bank]['parity_bytes'] or meta[9] not in (0x43, 0x44, 0x45, 0x46, 0x47, 0x49, 0x4f):
                        raise ValueError('Unexpected page type or parity in an FTL control block')
                    observed = dict(vpage=vpage, bank=bank, row=physical * ppb + page,
                                    page_type=f'{meta[9]:02x}', usn=struct.unpack_from('<I', meta)[0],
                                    index=struct.unpack_from('<I', meta, 4)[0],
                                    data_sha256=hashlib.sha256(data).hexdigest(), exact_parity=True)
                    if meta[9] == 0x43:
                        observed['context_control_blocks'] = list(struct.unpack_from('<3H', data, 0x312))
                        observed['context_control_page'] = struct.unpack_from('<I', data, 0x318)[0]
                        observed['context_clean_flag'] = struct.unpack_from('<I', data, 0x31c)[0]
                    entry['pages'].append(observed)
                    save()
                save()
                print(f'Control block {block}: {len(entry["pages"])} metadata pages captured', flush=True)
            populated = [b for b in result['control_blocks'] if b['pages']]
            if not populated:
                raise ValueError('No populated FTL control metadata')
            sequences = [p['usn'] for b in populated for p in b['pages']]
            if max(sequences) - min(sequences) >= 0x80000000:
                raise ValueError('Wrapped FTL sequence ordering needs separate qualification')
            newest = min(b['pages'][0]['usn'] for b in populated)
            peers = [b for b in populated if b['pages'][0]['usn'] == newest]
            if len(peers) != 1:
                raise ValueError('Newest FTL control block is ambiguous')
            newest_block = peers[0]
            candidates = [(b['virtual_block'], p) for b in populated for p in b['pages']
                          if p['page_type'] == '43']
            if not candidates:
                raise ValueError('No committed Whimory context found')
            commit_usn = min(p['usn'] for _, p in candidates)
            commits = [(b, p) for b, p in candidates if p['usn'] == commit_usn]
            if len(commits) != 1:
                raise ValueError('Newest committed Whimory context is ambiguous')
            block, commit = commits[0]
            result['latest_committed_context'] = dict(virtual_block=block, **commit)
            result['newest_control_block'] = newest_block['virtual_block']
            clean_tail = (block == newest_block['virtual_block'] and
                          newest_block['pages'][-1] == commit and
                          commit['context_clean_flag'] == 1 and
                          commit['context_control_blocks'] == control and
                          commit['context_control_page'] == block * ppb * len(banks) + commit['vpage'])
            result['newer_metadata_after_commit'] = any(p['usn'] < commit_usn
                for b in populated for p in b['pages'])
            result['requires_dirty_replay'] = not clean_tail
            result['commit_state'] = 'clean-control-tail' if clean_tail else 'replay-required'
        result['phase'] = 'captured'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


def scan(directory, vfl_directory, ftl_directory, output):
    """Classify superblock endpoints for read-only dirty-mount research."""
    report, _ = _runtime_artifacts(directory)
    if 'read-exact-nand-metadata' not in report.get('capabilities', []):
        raise ValueError('A native ECC metadata runtime is required')
    if 'ram-session-binding' not in report.get('capabilities', []):
        raise ValueError('A RAM session binding is required for reusable scan evidence')
    vfl_root, ftl_root = _output(vfl_directory), _output(ftl_directory)
    vfl_bytes = (vfl_root / 'manifest.json').read_bytes()
    vfl = json.loads(vfl_bytes)
    ftl = json.loads((ftl_root / 'manifest.json').read_text(encoding='utf-8'))
    if (vfl.get('format') != 'linnet-n58-vsvfl-inspection-v1' or vfl.get('phase') != 'captured' or
            ftl.get('format') != 'linnet-n58-ftl-metadata-v1' or ftl.get('phase') != 'captured' or
            ftl.get('source_vfl_manifest_sha256') != hashlib.sha256(vfl_bytes).hexdigest()):
        raise ValueError('Matching completed VSVFL and FTL control captures are required')
    banks = vfl['banks']
    if ([b['bank'] for b in banks] not in ([0, 1], [0, 1, 2, 3]) or
            any(b['geometry'] != banks[0]['geometry'] for b in banks)):
        raise ValueError('Unknown or inconsistent chip population')
    geometry = banks[0]['geometry']
    ppb, blocks, spare = geometry['pages_per_block'], geometry['blocks'], geometry['spare_bytes']
    if geometry['page_bytes'] != 4096 or ppb != 128 or spare not in (128, 218):
        raise ValueError('Unsupported metadata scan geometry')
    contexts = []
    for saved in ftl['vfl_contexts']:
        filename = f'bank-{saved["bank"]}-row-{saved["row"]:06x}.bin'
        matches = [c for c in ftl['captures'] if c['file'] == filename]
        if len(matches) != 1:
            raise ValueError('Missing or ambiguous control-context capture')
        raw = _read(ftl_root / filename, 4352, matches[0]['sha256'])
        parsed = context(raw, blocks=blocks, pages_per_block=ppb, row=saved['row'])
        if parsed['ways'] != 1 or parsed['vendor_type'] != '00010001':
            raise ValueError('This scan requires qualified one-way address translation')
        data, _, _ = decode_page(raw)
        pool = parsed['pool_start']
        remaps, bad = one_way_pool(data, blocks=blocks, usable=parsed['usable_blocks'], pool=pool)
        contexts.append(dict(parsed, raw=raw, remaps=remaps, bad_blocks=bad,
                             row=saved['row'], bank=saved['bank']))
    if [c['bank'] for c in contexts] != list(range(len(banks))):
        raise ValueError('Context chip enables are incomplete or reordered')
    usable = min(c['usable_blocks'] for c in contexts)
    if any(c['usable_blocks'] != usable for c in contexts) or not 23 < usable <= blocks:
        raise ValueError('Inconsistent virtual geometry')
    root = _output(output)
    root.mkdir(exist_ok=False)
    result = dict(format='linnet-n58-ftl-endpoint-scan-v1', phase='selected',
                  persistent_writes=False, media_payloads_exported=False,
                  filesystem_mount_qualified=False, usable_superblocks=usable,
                  chip_count=len(banks), pages_per_superblock=ppb * len(banks),
                  completed_blocks=0, classifications={}, closed_candidates=[], log_candidates=[],
                  source_ftl_manifest_sha256=hashlib.sha256((ftl_root / 'manifest.json').read_bytes()).hexdigest())
    def save():
        (root / 'manifest.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        device, result['identity'] = connect(report['build_id'])
        with device, (root / 'blocks.jsonl').open('x', encoding='utf-8') as journal:
            from tools.link.nano4_monitor import _hardware_idle
            _hardware_idle(device, report)
            token = secrets.randbelow(0xffffffff) + 1
            ram_session(device, token, claim=True)
            result['ram_session'] = f'{token:08x}'
            ids = device.control(0xc0, 0x58, length=64, timeout_ms=10000)
            if ids != device.control(0xc0, 0x58, length=64, timeout_ms=10000):
                raise RuntimeError('NAND identity is unstable')
            for bank in range(4):
                expected = bytes.fromhex(banks[bank]['chip_id']) if bank < len(banks) else b'\xff' * 12
                if (struct.unpack_from('<I', ids, bank * 16)[0] or
                        ids[bank * 16 + 4:bank * 16 + 16] != expected):
                    raise ValueError('Live NAND population differs from the capture')
            def checked(bank, row):
                return checked_native_metadata(device, bank, row, spare, contexts[bank]['parity_bytes'],
                    correct='read-corrected-nand-metadata' in report['capabilities'])
            import zlib
            for c in contexts:
                live = checked(c['bank'], c['row'])
                if (not live['exact_parity'] or
                        live.get('canonical_crc32', live['crc32']) !=
                        f'{zlib.crc32(c["raw"][:10 + 8 * (512 + c["parity_bytes"])]):08x}'):
                    raise RuntimeError('VSVFL context changed; refresh the prerequisite captures')
            sbpages = ppb * len(banks)
            for block in range(usable):
                entry = dict(virtual_block=block, classification='unclassified', pages=[])
                for vpage in (sbpages - 1, 0):
                    bank = vpage % len(banks)
                    physical = contexts[bank]['remaps'].get(block, block)
                    if physical in contexts[bank]['bad_blocks'] or not 0 <= physical < blocks:
                        raise ValueError('VSVFL destination is bad or has an unexplained remap chain')
                    page = checked(bank, physical * ppb + vpage // len(banks))
                    entry['pages'].append(dict(vpage=vpage, **page))
                    if page['exact_parity']:
                        meta = bytes.fromhex(page['metadata'])
                        page_type = meta[9]
                        if page_type in (0x40, 0x41):
                            if meta[8] != 0xff:
                                entry['classification'] = 'error-marked-data'
                                break
                            lpn, sequence = struct.unpack_from('<2I', meta)
                            if lpn // sbpages >= usable - 23:
                                entry['classification'] = 'data-index-out-of-bounds'
                                break
                            entry.update(logical_block=lpn // sbpages, sequence=sequence)
                            if vpage == sbpages - 1 and page_type == 0x41:
                                if lpn % sbpages == vpage:
                                    entry['classification'] = 'closed-sequential-candidate'
                                    result['closed_candidates'].append(dict(virtual_block=block,
                                        logical_block=lpn // sbpages, sequence=sequence))
                                else:
                                    entry['classification'] = 'closed-index-disagrees'
                            else:
                                entry['classification'] = 'open-log-candidate'
                                result['log_candidates'].append(dict(virtual_block=block,
                                    logical_block=lpn // sbpages, sequence=sequence))
                            break
                        entry['classification'] = f'metadata-type-{page_type:02x}'
                        break
                else:
                    if all(p['erased'] for p in entry['pages']):
                        entry['classification'] = 'erased-endpoints'
                    elif any(p['status'] == 3 for p in entry['pages']):
                        entry['classification'] = 'uncorrected-ecc-endpoint'
                journal.write(json.dumps(entry, separators=(',', ':')) + '\n')
                journal.flush()
                name = entry['classification']
                result['classifications'][name] = result['classifications'].get(name, 0) + 1
                result['completed_blocks'] = block + 1
                if (block + 1) % 64 == 0:
                    ram_session(device, token)
                    save()
                    print(f'Classified {block + 1}/{usable} superblocks', flush=True)
            from tools.link.nano4_memory import verify_runtime_execution
            result['execution_after_scan'] = verify_runtime_execution(device, report)
            ram_session(device, token)
        result['journal_sha256'] = hashlib.sha256((root / 'blocks.jsonl').read_bytes()).hexdigest()
        result['phase'] = 'captured'
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--vfl-directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--scan-endpoints', action='store_true')
    parser.add_argument('--ftl-directory', type=Path)
    args = parser.parse_args()
    if args.scan_endpoints:
        if not args.ftl_directory:
            parser.error('--scan-endpoints requires --ftl-directory')
        report = scan(args.directory, args.vfl_directory, args.ftl_directory, args.output)
    else:
        report = inspect(args.directory, args.vfl_directory, args.output)
    print(json.dumps(dict(phase=report['phase'], persistent_writes=report['persistent_writes'],
                         completed_blocks=report.get('completed_blocks'),
                         captures=len(report.get('captures', []))), indent=2))
