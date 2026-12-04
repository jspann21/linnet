"""Read-only Nano translation recovery and filesystem-layout investigation.

Model-wide one-way VSVFL/Whimory format only. Map evidence is bound to the
running RAM session, independently of unit identifiers. No NAND writes.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct
import zlib

from tools.link.nano4_dfu import _read
from tools.link.nano4_ftl import page_metadata, ram_session, checked_native_metadata
from tools.link.nano4_memory import verify_runtime_execution
from tools.link.nano4_monitor import _runtime_artifacts, _output, connect, raw_page, _hardware_idle
from tools.link.nano4_vfl import context, decode_page, one_way_pool
from tools.link.nano4_ecc import decode_page as correct_page
from tools.link.nano4_ecc import repair_page


def _manifest(root, format):
    path = root / 'manifest.json'
    if path.is_symlink() or not 1 <= path.stat().st_size <= 8 * 1024 * 1024:
        raise ValueError('Invalid translation evidence manifest')
    data = path.read_bytes()
    report = json.loads(data)
    if report.get('format') != format or report.get('phase') != 'captured':
        raise ValueError('Completed translation evidence is required')
    return report, hashlib.sha256(data).hexdigest()


class UnmappedPage(ValueError):
    pass


class ReadOnlyTranslation:
    def __init__(self, directory, vfl_directory, ftl_directory, scan_directory):
        self.report, _ = _runtime_artifacts(directory)
        vfl_root, ftl_root, scan_root = map(_output, (vfl_directory, ftl_directory, scan_directory))
        vfl, vfl_hash = _manifest(vfl_root, 'linnet-n58-vsvfl-inspection-v1')
        ftl, ftl_hash = _manifest(ftl_root, 'linnet-n58-ftl-metadata-v1')
        scan, self.scan_hash = _manifest(scan_root, 'linnet-n58-ftl-endpoint-scan-v1')
        if (ftl['source_vfl_manifest_sha256'] != vfl_hash or
                scan['source_ftl_manifest_sha256'] != ftl_hash or
                scan['identity']['build_id'] != self.report['build_id'] or
                not {'read-exact-nand-metadata', 'ram-session-binding'} <= set(self.report['capabilities'])):
            raise ValueError('Translation evidence differs from the live runtime or prerequisite capture')
        self.token = int(scan['ram_session'], 16)
        self.banks = vfl['banks']
        if ([b['bank'] for b in self.banks] not in ([0, 1], [0, 1, 2, 3]) or
                any(b['geometry'] != self.banks[0]['geometry'] for b in self.banks)):
            raise ValueError('Unsupported NAND population')
        self.geometry = self.banks[0]['geometry']
        self.spare = self.geometry['spare_bytes']
        if (self.geometry['page_bytes'] != 4096 or self.geometry['pages_per_block'] != 128 or
                self.spare not in (128, 218)):
            raise ValueError('Unsupported native translation geometry')
        self.contexts = []
        for saved in ftl['vfl_contexts']:
            filename = f'bank-{saved["bank"]}-row-{saved["row"]:06x}.bin'
            matches = [c for c in ftl['captures'] if c['file'] == filename]
            if len(matches) != 1:
                raise ValueError('Missing or ambiguous VSVFL context')
            raw = _read(ftl_root / filename, 4352, matches[0]['sha256'])
            parsed = context(raw, blocks=self.geometry['blocks'], pages_per_block=128, row=saved['row'])
            if parsed['ways'] != 1 or parsed['vendor_type'] != '00010001':
                raise ValueError('Only one-way VSVFL is admitted')
            data, _, _ = decode_page(raw)
            pool = parsed['pool_start']
            remaps, bad = one_way_pool(data, blocks=self.geometry['blocks'], usable=parsed['usable_blocks'], pool=pool)
            self.contexts.append(dict(parsed, remaps=remaps, bad_blocks=bad, bank=saved['bank'], row=saved['row'],
                                      crc32=f'{zlib.crc32(raw[:10 + 8 * (512 + parsed["parity_bytes"])]):08x}'))
        if [c['bank'] for c in self.contexts] != list(range(len(self.banks))):
            raise ValueError('Incomplete VSVFL population')
        self.usable = min(c['usable_blocks'] for c in self.contexts)
        self.sbpages = 128 * len(self.banks)
        self.logical_pages = (self.usable - 23) * self.sbpages
        if (not 23 < self.usable <= self.geometry['blocks'] or
                any(c['usable_blocks'] != self.usable for c in self.contexts) or
                scan['usable_superblocks'] != self.usable or scan['completed_blocks'] != self.usable or
                scan['pages_per_superblock'] != self.sbpages):
            raise ValueError('Incomplete endpoint scan or inconsistent virtual geometry')
        journal = scan_root / 'blocks.jsonl'
        if journal.is_symlink() or not 1 <= journal.stat().st_size <= 16 * 1024 * 1024:
            raise ValueError('Invalid endpoint journal')
        raw = journal.read_bytes()
        if hashlib.sha256(raw).hexdigest() != scan['journal_sha256']:
            raise ValueError('Endpoint journal hash differs')
        entries = [json.loads(line) for line in raw.splitlines()]
        if [e['virtual_block'] for e in entries] != list(range(self.usable)):
            raise ValueError('Endpoint journal is incomplete or reordered')
        if dict(Counter(e['classification'] for e in entries)) != scan['classifications']:
            raise ValueError('Endpoint classification counts disagree')
        self.base, self.logs, self.overrides = {}, [], {}
        allowed = {'closed-sequential-candidate', 'open-log-candidate', 'erased-endpoints',
                   'metadata-type-43', 'metadata-type-44', 'metadata-type-45', 'metadata-type-46',
                   'metadata-type-47', 'metadata-type-49', 'metadata-type-4f', 'metadata-type-80'}
        for entry in entries:
            kind = entry['classification']
            if kind not in allowed:
                raise ValueError('Unresolved endpoint/ECC failure prevents translation recovery')
            if kind == 'closed-sequential-candidate':
                block = entry['logical_block']
                previous = self.base.get(block)
                if previous and previous['sequence'] == entry['sequence']:
                    raise ValueError('Equal-sequence closed blocks need separate admission')
                if previous is None or entry['sequence'] > previous['sequence']:
                    self.base[block] = dict(virtual_block=entry['virtual_block'], sequence=entry['sequence'])
            elif kind == 'open-log-candidate':
                self.logs.append(dict(virtual_block=entry['virtual_block'], logical_block=entry['logical_block']))
        sequences = [e['sequence'] for e in entries if 'sequence' in e]
        if sequences and max(sequences) - min(sequences) >= 0x80000000:
            raise ValueError('Wrapped data sequence ordering is unqualified')
        self.sequence_min = min(sequences, default=0)
        self.sequence_max = max(sequences, default=0)
        self.recovered = False
        self.admitted = False
        self.cache = {}
        self.corrections = []
        self.media_payloads_exported = False

    def physical(self, block, vpage):
        if not 0 <= block < self.usable or not 0 <= vpage < self.sbpages:
            raise ValueError('Virtual address is outside the admitted geometry')
        bank = vpage % len(self.contexts)
        physical = self.contexts[bank]['remaps'].get(block, block)
        if physical in self.contexts[bank]['bad_blocks'] or not 0 <= physical < self.geometry['blocks']:
            raise ValueError('VSVFL destination is bad or has an unexplained remap chain')
        return bank, physical * 128 + vpage // len(self.contexts)

    def checked_metadata(self, device, block, vpage):
        bank, row = self.physical(block, vpage)
        if 'read-corrected-nand-metadata' in self.report['capabilities']:
            return checked_native_metadata(device, bank, row, self.spare,
                self.contexts[bank]['parity_bytes'], correct=True)
        first = page_metadata(device, bank, row, self.spare)
        second = page_metadata(device, bank, row, self.spare)
        parity = self.contexts[bank]['parity_bytes']
        if first != second or first['status'] == 3 or (first['exact_parity'] and parity == 13):
            self.media_payloads_exported = True
            raw = raw_page(device, bank, row)
            another = raw_page(device, bank, row)
            fixed, positions = repair_page(raw, parity)
            independent, other_positions = repair_page(another, parity)
            covered = 10 + 8 * (512 + parity)
            if fixed[:covered] != independent[:covered]:
                raise RuntimeError('Independent ECC-corrected page reads differ')
            data, meta, positions = correct_page(raw, parity)
            canonical = f'{zlib.crc32(fixed[:covered]):08x}'
            for native in (first, second):
                if native['erased'] or (native['exact_parity'] and native['metadata'] != meta.hex()):
                    raise RuntimeError('Native and corrected page metadata disagree')
                if native['exact_parity'] and parity == 26 and native['crc32'] != canonical:
                    raise RuntimeError('Native exact data disagrees with corrected reads')
            correction = dict(bank=bank, row=row, bit_positions=positions,
                              independent_bit_positions=other_positions,
                              native_observations=[dict(first), dict(second)],
                              corrected_data_sha256=hashlib.sha256(data).hexdigest())
            self.corrections.append(correction)
            first.update(status=1, native_status=3, parity_bytes=parity, metadata=meta.hex(),
                         exact_parity=True, raw_exact_parity=False,
                         canonical_crc32=canonical,
                         host_correction_verified=True, correction=correction)
        elif first['exact_parity']:
            first['canonical_crc32'] = first['crc32']
        if first['exact_parity'] and first['parity_bytes'] != self.contexts[bank]['parity_bytes']:
            raise ValueError('Filesystem parity differs from its VSVFL context')
        return first

    def admit(self, device):
        _hardware_idle(device, self.report)
        ram_session(device, self.token)
        ids = device.control(0xc0, 0x58, length=64, timeout_ms=10000)
        if ids != device.control(0xc0, 0x58, length=64, timeout_ms=10000):
            raise RuntimeError('Unstable NAND identification')
        for bank in range(4):
            chip = bytes.fromhex(self.banks[bank]['chip_id']) if bank < len(self.banks) else b'\xff' * 12
            if struct.unpack_from('<I', ids, bank * 16)[0] or ids[bank * 16 + 4:bank * 16 + 16] != chip:
                raise ValueError('NAND population differs from scan evidence')
        for c in self.contexts:
            first = checked_native_metadata(device, c['bank'], c['row'], self.spare, c['parity_bytes'],
                correct='read-corrected-nand-metadata' in self.report['capabilities'])
            if (not first['exact_parity'] or first.get('canonical_crc32', first['crc32']) != c['crc32']):
                raise RuntimeError('VSVFL changed; refresh the translation scan')
        self.admitted = True

    def _log_page(self, candidate, vpage, observed):
        if observed['erased']:
            return
        if not observed['exact_parity'] or observed['status'] != 1:
            raise ValueError('Uncorrected log page cannot enter the recovered map')
        meta = bytes.fromhex(observed['metadata'])
        if len(meta) != 10:
            raise ValueError('Invalid log metadata size')
        lpn, sequence = struct.unpack_from('<2I', meta)
        self.sequence_min = min(self.sequence_min, sequence)
        self.sequence_max = max(self.sequence_max, sequence)
        if self.sequence_max - self.sequence_min >= 0x80000000:
            raise ValueError('Interior log sequence crosses an unqualified wrap range')
        if meta[8] != 0xff or meta[9] not in (0x40, 0x41) or lpn // self.sbpages != candidate['logical_block']:
            raise ValueError('Mixed or unsupported logical contents in an open log')
        base = self.base.get(lpn // self.sbpages)
        if base and sequence == base['sequence']:
            raise ValueError('Equal log/base sequences require separate admission')
        if base is None or sequence > base['sequence']:
            previous = self.overrides.get(lpn)
            replacement = dict(virtual_block=candidate['virtual_block'], vpage=vpage,
                               sequence=sequence)
            if observed.get('host_correction_verified') and 'canonical_crc32' not in observed:
                replacement['expected_data_sha256'] = observed['correction']['corrected_data_sha256']
            else:
                replacement['canonical_crc32'] = observed.get('canonical_crc32', observed['crc32'])
            if previous and sequence == previous['sequence'] and previous['virtual_block'] != candidate['virtual_block']:
                raise ValueError('Equal-sequence copies in different logs are ambiguous')
            if previous is None or sequence >= previous['sequence']:
                self.overrides[lpn] = replacement

    def load_recovery(self, directory):
        root = _output(directory)
        path = root / 'manifest.json'
        if path.is_symlink() or not 1 <= path.stat().st_size <= 8 * 1024 * 1024:
            raise ValueError('Invalid replay evidence')
        result = json.loads(path.read_text(encoding='utf-8'))
        if (result.get('format') != 'linnet-n58-readonly-replay-v1' or
                result.get('phase') != 'reconstructed-readonly' or
                result.get('scan_sha256') != self.scan_hash or
                result.get('ram_session') != f'{self.token:08x}' or
                result.get('base_blocks') != len(self.base) or
                len(result.get('logs', [])) != len(self.logs)):
            raise ValueError('Replay evidence differs from this RAM session or scan')
        self.overrides = {}
        for candidate, record in zip(self.logs, result['logs']):
            if (any(record.get(k) != candidate[k] for k in candidate) or
                    [p['vpage'] for p in record['pages']] != list(range(self.sbpages))):
                raise ValueError('Incomplete or reordered log evidence')
            for observed in record['pages']:
                bank, row = self.physical(candidate['virtual_block'], observed['vpage'])
                if (observed['bank'], observed['row']) != (bank, row):
                    raise ValueError('Log evidence address differs from VSVFL')
                self._log_page(candidate, observed['vpage'], observed)
        if len(self.overrides) != result['log_page_overrides']:
            raise ValueError('Replayed page count differs')
        self.recovered = True
        self.admitted = False

    def recover(self, device, output, *, resume=None):
        root = _output(output)
        root.mkdir(exist_ok=False)
        result = dict(format='linnet-n58-readonly-replay-v1', phase='selected',
                      scan_sha256=self.scan_hash, ram_session=f'{self.token:08x}',
                      persistent_writes=False, media_payloads_exported=False,
                      filesystem_mount_qualified=False, logs=[])
        def save():
            result['media_payloads_exported'] = self.media_payloads_exported
            result['corrections'] = self.corrections
            (root / 'manifest.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        save()
        try:
            self.admit(device)
            if resume is not None:
                path = _output(resume) / 'manifest.json'
                if path.is_symlink() or not 1 <= path.stat().st_size <= 8 * 1024 * 1024:
                    raise ValueError('Invalid partial replay receipt')
                previous = json.loads(path.read_text(encoding='utf-8'))
                if (previous.get('format') != result['format'] or previous.get('phase') not in ('failed', 'selected', 'reading-logs') or
                        previous.get('scan_sha256') != self.scan_hash or
                        previous.get('ram_session') != f'{self.token:08x}' or
                        len(previous.get('logs', [])) > len(self.logs)):
                    raise ValueError('Partial replay belongs to a different scan or RAM session')
                for i, record in enumerate(previous['logs']):
                    candidate = self.logs[i]
                    if (any(record.get(k) != candidate[k] for k in candidate) or
                            len(record['pages']) > self.sbpages or
                            [p['vpage'] for p in record['pages']] != list(range(len(record['pages']))) or
                            (i + 1 < len(previous['logs']) and len(record['pages']) != self.sbpages)):
                        raise ValueError('Partial replay is incomplete or reordered')
                    for observed in record['pages']:
                        if (observed['bank'], observed['row']) != self.physical(candidate['virtual_block'], observed['vpage']):
                            raise ValueError('Partial replay address differs from VSVFL')
                        self._log_page(candidate, observed['vpage'], observed)
                    result['logs'].append(record)
                self.corrections = previous.get('corrections', [])
                self.media_payloads_exported = previous.get('media_payloads_exported', False)
                known = {(c['bank'], c['row'], c['corrected_data_sha256']) for c in self.corrections}
                for record in result['logs']:
                    for observed in record['pages']:
                        if observed.get('host_correction_verified'):
                            self.media_payloads_exported = True
                            correction = observed['correction']
                            key = (correction['bank'], correction['row'], correction['corrected_data_sha256'])
                            if key not in known:
                                self.corrections.append(correction)
                                known.add(key)
                result['resumed_manifest_sha256'] = hashlib.sha256(path.read_bytes()).hexdigest()
            result['phase'] = 'reading-logs'
            for i, candidate in enumerate(self.logs):
                if i < len(result['logs']):
                    record = result['logs'][i]
                else:
                    record = dict(**candidate, pages=[])
                    result['logs'].append(record)
                print(f'Reading log metadata for virtual block {candidate["virtual_block"]}', flush=True)
                for vpage in range(len(record['pages']), self.sbpages):
                    observed = self.checked_metadata(device, candidate['virtual_block'], vpage)
                    record['pages'].append(dict(vpage=vpage, **observed))
                    self._log_page(candidate, vpage, observed)
                    if (vpage + 1) % 32 == 0:
                        ram_session(device, self.token)
                        save()
                save()
                print(f'Log block {candidate["virtual_block"]}: {len(record["pages"])} pages checked', flush=True)
            ram_session(device, self.token)
            execution = verify_runtime_execution(device, self.report)
            result.update(phase='reconstructed-readonly', base_blocks=len(self.base),
                          log_page_overrides=len(self.overrides),
                          execution=execution)
            (root / 'map.json').write_text(json.dumps(dict(base=self.base, overrides=self.overrides), indent=2) + '\n', encoding='utf-8')
            self.recovered = True
            return result
        except Exception as error:
            result.update(phase='failed', error_type=type(error).__name__, error=str(error))
            raise
        finally:
            result['media_payloads_exported'] = self.media_payloads_exported
            result['corrections'] = self.corrections
            save()

    def read_page(self, device, lpn):
        if not self.recovered or type(lpn) is not int or not 0 <= lpn < self.logical_pages:
            raise ValueError('A recovered translation and in-bounds logical page are required')
        if not self.admitted:
            self.admit(device)
        ram_session(device, self.token)
        if lpn in self.cache:
            return self.cache[lpn]
        selected = self.overrides.get(lpn)
        if selected is None:
            base = self.base.get(lpn // self.sbpages)
            if base is None:
                raise UnmappedPage('Logical page has no verified base or log copy')
            selected = dict(base, vpage=lpn % self.sbpages)
        block, vpage = selected['virtual_block'], selected['vpage']
        observed = self.checked_metadata(device, block, vpage)
        if not observed['exact_parity']:
            raise UnmappedPage('Mapped logical page is erased')
        meta = bytes.fromhex(observed['metadata'])
        if meta[8] != 0xff or struct.unpack_from('<2I', meta) != (lpn, selected['sequence']) or meta[9] not in (0x40, 0x41):
            raise RuntimeError('Mapped page identity/sequence differs from recovery evidence')
        canonical = observed.get('canonical_crc32', observed['crc32'])
        if selected.get('canonical_crc32', selected.get('crc32', canonical)) != canonical:
            raise RuntimeError('Recovered log page changed')
        bank, row = self.physical(block, vpage)
        raw = raw_page(device, bank, row)
        another = raw_page(device, bank, row)
        parity = observed['parity_bytes']
        fixed, _ = repair_page(raw, parity)
        independent, _ = repair_page(another, parity)
        covered = 10 + 8 * (512 + parity)
        if fixed[:covered] != independent[:covered] or canonical != f'{zlib.crc32(fixed[:covered]):08x}':
            raise RuntimeError('Independent corrected page reads differ from recovered metadata')
        data, actual_meta, _ = correct_page(raw, parity)
        if actual_meta != meta:
            raise RuntimeError('Host and native BCH decoding disagree')
        if (selected.get('expected_data_sha256') and
                hashlib.sha256(data).hexdigest() != selected['expected_data_sha256']):
            raise RuntimeError('Corrected page differs from the captured logical data hash')
        ram_session(device, self.token)
        if len(self.cache) >= 32:
            self.cache.pop(next(iter(self.cache)))
        self.cache[lpn] = data
        return data

    def read_bytes(self, device, offset, count):
        if (any(type(n) is not int for n in (offset, count)) or offset < 0 or
                not 1 <= count <= 65536 or offset + count > self.logical_pages * 4096):
            raise ValueError('Logical byte read exceeds the admitted volume')
        first, last = offset // 4096, (offset + count - 1) // 4096
        data = b''.join(self.read_page(device, lpn) for lpn in range(first, last + 1))
        return data[offset % 4096:offset % 4096 + count]


def _partitions(data):
    if len(data) < 512 or data[510:512] != b'\x55\xaa':
        raise ValueError('Invalid partition-table signature')
    entries = []
    for i in range(4):
        entry = data[446 + i * 16:462 + i * 16]
        kind, start, sectors = entry[4], *struct.unpack_from('<2I', entry, 8)
        if kind and sectors:
            if entry[0] not in (0, 0x80) or not start:
                raise ValueError('Invalid partition bounds or boot indicator')
            entries.append(dict(index=i, type=kind, start=start, sectors=sectors))
    return entries


def _fat32_bpb(data, limit):
    if len(data) < 512 or data[510:512] != b'\x55\xaa':
        return None
    sector, cluster, reserved, fats = struct.unpack_from('<HBHB', data, 11)
    total, fat_size, flags, version, root = struct.unpack_from('<IIHHI', data, 32)
    info, backup = struct.unpack_from('<2H', data, 48)
    if (sector not in (512, 1024, 2048, 4096) or not cluster or cluster & (cluster - 1) or cluster > 128 or
            not reserved or fats not in (1, 2) or not total or not fat_size or version or
            struct.unpack_from('<H', data, 17)[0] or struct.unpack_from('<H', data, 22)[0] or
            total * sector > limit or reserved + fats * fat_size >= total):
        return None
    clusters = (total - reserved - fats * fat_size) // cluster
    active = flags & 15 if flags & 0x80 else 0
    if not 65525 <= clusters < 0x0ffffff5 or not 2 <= root < clusters + 2 or active >= fats:
        return None
    if fat_size * sector < (clusters + 2) * 4:
        return None
    return dict(bytes_per_sector=sector, sectors_per_cluster=cluster, reserved=reserved,
                fats=fats, total_sectors=total, fat_sectors=fat_size, root_cluster=root,
                fsinfo=info, backup=backup, clusters=clusters, active_fat=active,
                mirrored=not bool(flags & 0x80))


def probe_layout(translation, device, output):
    root = _output(output)
    root.mkdir(exist_ok=False)
    result = dict(format='linnet-n58-filesystem-layout-v1', phase='selected', persistent_writes=False,
                  filesystem_mount_qualified=False, scan_sha256=translation.scan_hash,
                  ram_session=f'{translation.token:08x}')
    try:
        translation.admit(device)
        outer = translation.read_page(device, 0)
        partitions = _partitions(outer)
        if any(p['start'] + p['sectors'] > translation.logical_pages for p in partitions):
            raise ValueError('Internal partition exceeds the recovered logical address space')
        media = [p for p in partitions if p['type'] in (0x0b, 0x0c)]
        if len(media) != 1:
            raise ValueError('No unique internal FAT32 media partition')
        media = media[0]
        base, limit = media['start'] * 4096, media['sectors'] * 4096
        first = translation.read_bytes(device, base, 4096)
        options = []
        direct = _fat32_bpb(first, limit)
        if direct:
            options.append((base, limit, direct, None))
        # A valid direct VBR has boot code in the MBR-entry byte range. Do not
        # interpret that code as speculative nested partition descriptors.
        inner = [] if direct else _partitions(first)
        candidates = [p for p in inner if p['type'] in (0x0b, 0x0c)]
        if len(candidates) > 1:
            raise ValueError('Ambiguous nested media partition table')
        if candidates:
            p = candidates[0]
            for sector_bytes in (512, 1024, 2048, 4096):
                offset, size = p['start'] * sector_bytes, p['sectors'] * sector_bytes
                if offset + size > limit:
                    continue
                try:
                    boot = translation.read_bytes(device, base + offset, 512)
                except UnmappedPage:
                    continue
                bpb = _fat32_bpb(boot, size)
                if bpb and bpb['bytes_per_sector'] == sector_bytes:
                    options.append((base + offset, size, bpb, dict(p, sector_bytes=sector_bytes)))
        if len(options) != 1:
            raise ValueError('FAT32 boot sector and sector units are absent or ambiguous')
        volume, size, bpb, nested = options[0]
        boot = translation.read_bytes(device, volume, 512)
        result.update(internal_partitions=partitions, media_partition=media,
                      nested_partition=nested, volume_byte_offset=volume,
                      volume_bytes=size, bpb=bpb)
        sector = bpb['bytes_per_sector']
        if 0 < bpb['backup'] < bpb['reserved']:
            backup = translation.read_bytes(device, volume + bpb['backup'] * sector, 512)
            if backup[510:512] != b'\x55\xaa' or backup[11:52] != boot[11:52]:
                raise ValueError('Primary and backup FAT32 geometry disagree')
            result['backup_geometry_verified'] = True
        if 0 < bpb['fsinfo'] < bpb['reserved']:
            info = translation.read_bytes(device, volume + bpb['fsinfo'] * sector, 512)
            result['fsinfo_signatures_valid'] = (info[:4] == b'RRaA' and info[484:488] == b'rrAa' and
                                                info[508:512] == b'\x00\x00\x55\xaa')
        fat_base = volume + bpb['reserved'] * sector
        data_base = fat_base + bpb['fats'] * bpb['fat_sectors'] * sector
        def fat_entry(cluster):
            offset = cluster * 4
            values = []
            selected = range(bpb['fats']) if bpb['mirrored'] else (bpb['active_fat'],)
            for index in selected:
                raw = translation.read_bytes(device, fat_base + index * bpb['fat_sectors'] * sector + offset, 4)
                values.append(int.from_bytes(raw, 'little') & 0x0fffffff)
            if len(set(values)) != 1:
                raise ValueError('FAT mirrors disagree on a root-directory link')
            return values[0]
        result['volume_dirty'] = not bool(fat_entry(1) & 0x08000000)
        cluster, seen, count, lfn = bpb['root_cluster'], set(), 0, None
        result['linnet_directory_present'] = False
        terminated = False
        while len(seen) < 32:
            if cluster in seen or not 2 <= cluster < bpb['clusters'] + 2:
                raise ValueError('Invalid or cyclic root-directory chain')
            seen.add(cluster)
            address = data_base + (cluster - 2) * bpb['sectors_per_cluster'] * sector
            for offset in range(0, bpb['sectors_per_cluster'] * sector, 512):
                entries = translation.read_bytes(device, address + offset, 512)
                for at in range(0, 512, 32):
                    entry = entries[at:at + 32]
                    if not entry[0]:
                        terminated = True
                        break
                    if entry[0] == 0xe5:
                        lfn = None
                        continue
                    if entry[11] == 0x0f:
                        lfn = None
                        if entry[0] == 0x41 and entry[12] == 0 and entry[26:28] == b'\x00\x00':
                            text = []
                            for pos in (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30):
                                value = int.from_bytes(entry[pos:pos + 2], 'little')
                                if value in (0, 0xffff):
                                    break
                                text.append(chr(value))
                            lfn = (''.join(text), entry[13])
                        continue
                    checksum = 0
                    for value in entry[:11]:
                        checksum = (((checksum & 1) << 7) + (checksum >> 1) + value) & 255
                    if lfn == ('.LINNET', checksum) and entry[11] & 0x10:
                        result['linnet_directory_present'] = True
                    lfn = None
                    count += 1
                if terminated:
                    break
            if terminated:
                break
            following = fat_entry(cluster)
            if following >= 0x0ffffff8:
                terminated = True
                break
            cluster = following
        if not terminated:
            raise ValueError('Root-directory probe exceeded its bounded chain length')
        result.update(phase='layout-and-root-verified', root_entries=count, root_clusters=len(seen),
                      execution=verify_runtime_execution(device, translation.report))
        return result
    except Exception as error:
        result.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        (root / 'manifest.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--vfl-directory', type=Path, required=True)
    parser.add_argument('--ftl-directory', type=Path, required=True)
    parser.add_argument('--scan-directory', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--resume-directory', type=Path)
    parser.add_argument('--recovery-directory', type=Path)
    parser.add_argument('--probe-layout', action='store_true')
    args = parser.parse_args()
    translation = ReadOnlyTranslation(args.directory, args.vfl_directory, args.ftl_directory, args.scan_directory)
    device, _ = connect(translation.report['build_id'])
    with device:
        if args.recovery_directory:
            if not args.probe_layout or args.resume_directory:
                parser.error('--recovery-directory requires --probe-layout and excludes --resume-directory')
            translation.load_recovery(args.recovery_directory)
            result = probe_layout(translation, device, args.output)
        else:
            if args.probe_layout:
                parser.error('--probe-layout requires --recovery-directory')
            result = translation.recover(device, args.output, resume=args.resume_directory)
    print(json.dumps({k: result[k] for k in ('phase', 'base_blocks', 'log_page_overrides',
                                           'root_entries', 'linnet_directory_present') if k in result}, indent=2))
