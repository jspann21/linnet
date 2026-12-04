"""Match a private Windows FAT32 file's extents to its on-disk FAT chain."""
import ctypes
from functools import lru_cache
from pathlib import Path
import re
import struct

from tools.link.nano4_volume import _fat32_bpb

PAGE = 4096
GROUP = 512 * PAGE


def short_names(path, root):
    """Obtain the FAT names of the open scratch file and all its directories."""
    if not re.fullmatch(r'L[0-9a-fA-F]{7}\.TMP', path.name):
        return ()
    query = ctypes.WinDLL('kernel32', use_last_error=True).GetShortPathNameW
    query.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32]
    query.restype = ctypes.c_uint32
    buf = ctypes.create_unicode_buffer(32768)
    length = query(str(path), buf, len(buf))
    if not 0 < length < len(buf):
        return ()
    names = []
    for component in Path(buf.value).relative_to(root).parts:
        match = re.fullmatch(r"([A-Z0-9!#$%&'()@^_`{}~-]{1,8})(?:\.([A-Z0-9!#$%&'()@^_`{}~-]{1,3}))?", component.upper())
        if not match:
            return ()
        names.append((match[1].ljust(8) + (match[2] or '').ljust(3)).encode('ascii'))
    return tuple(names)


def volume_page(owner, sector):
    """Read one partition sector without triggering FastFAT's first-DASD-read flush."""
    limit = owner.identity['partition_bytes']
    base = owner.identity['partition_offset']
    if owner.handle is None or base % PAGE or sector < 0 or (sector + 1) * PAGE > limit:
        raise ValueError('File extent exceeded its mounted partition')
    lba = base // PAGE + sector
    cdb = b'\x28\x00' + struct.pack('>I', lba) + b'\x00\x00\x01\x00'
    return owner.exchange(cdb, PAGE)


def free_bitmap_run(owner, first, count):
    """Read Windows' live volume allocation bitmap for a proposed adjacent run."""
    if first < 0 or not 0 < count <= 512 or first // 65536 != (first + count - 1) // 65536:
        return False
    start = ctypes.c_int64(first)
    buffer = ctypes.create_string_buffer(max(24, 16 + (count + 14) // 8))
    size = ctypes.c_uint32()
    ok = owner.kernel.DeviceIoControl(owner.handle, 0x9006f, ctypes.byref(start), 8,
                                      buffer, len(buffer), ctypes.byref(size), None)
    if not ok and ctypes.get_last_error() != 234:  # ERROR_MORE_DATA after the requested bitmap prefix
        return False
    if size.value < 16:
        return False
    base, bits = struct.unpack_from('<qq', buffer)
    skip = first - base
    if not 0 <= skip <= 7 or skip + count > bits or skip + count > (size.value - 16) * 8:
        return False
    used = int.from_bytes(buffer.raw[16:size.value], 'little') >> skip
    return not (used & ((1 << count) - 1))


def allocation_group(read_page, identity, names, file_bytes, windows_clusters,
                     file_offset, media_first_page):
    """Return the file and disk offsets of the first owned, complete aligned group.

    windows_clusters maps VCNs starting at zero to zero-based LCNs. FAT32
    numbers the corresponding clusters starting at two. Both mirrors must
    describe exactly the same chain through the proposed group.
    """
    if not names or not windows_clusters or file_bytes < 0 or file_offset < 0:
        return None
    read = lru_cache(maxsize=32)(read_page)
    boot = read(0)
    bpb = _fat32_bpb(boot, identity['partition_bytes'])
    if (not bpb or bpb['bytes_per_sector'] != PAGE or bpb['fats'] != 2 or
            not bpb['mirrored'] or identity['sector_bytes'] != PAGE or
            identity['partition_offset'] % PAGE or
            f'{struct.unpack_from("<I", boot, 67)[0]:08X}' != identity['volume_serial']):
        return None
    spc = bpb['sectors_per_cluster']
    first = bpb['reserved'] + 2 * bpb['fat_sectors']
    cluster_limit = bpb['clusters'] + 2
    def chain(start):
        visited = set()
        while 2 <= start < cluster_limit and start not in visited:
            visited.add(start)
            fat_sector = bpb['reserved'] + start * 4 // PAGE
            values = [struct.unpack_from('<I', read(fat_sector + mirror * bpb['fat_sectors']),
                                         start * 4 % PAGE)[0] & 0x0fffffff for mirror in range(2)]
            if values[0] != values[1]:
                raise ValueError('Native scratch allocation differs between FAT mirrors')
            following = values[0]
            if following < 0x0ffffff8 and (not 2 <= following < cluster_limit or following in visited):
                raise ValueError('Native scratch file has an invalid FAT allocation')
            yield start
            start = following
            if following >= 0x0ffffff8:
                return
        raise ValueError('Invalid FAT chain for the native scratch file')

    current = bpb['root_cluster']
    for index, name in enumerate(names):
        entry = None
        for cluster in chain(current):
            for sector in range(first + (cluster - 2) * spc, first + (cluster - 1) * spc):
                page = read(sector)
                for pos in range(0, PAGE, 32):
                    row = page[pos:pos + 32]
                    if row[0] == 0:
                        return None
                    if row[0] != 0xe5 and row[11] != 0x0f and row[:11] == name:
                        entry = row
                        break
                if entry is not None:
                    break
            if entry is not None:
                break
        if entry is None or entry[11] & 0x08 or bool(entry[11] & 0x10) != (index < len(names) - 1):
            return None
        current = struct.unpack_from('<H', entry, 20)[0] << 16 | struct.unpack_from('<H', entry, 26)[0]
        if not 2 <= current < cluster_limit:
            return None
    if struct.unpack_from('<I', entry, 28)[0] != file_bytes:
        return None

    cluster_bytes = spc * PAGE
    disk_first = identity['partition_offset'] // PAGE + first
    contiguous = 0
    previous = None
    for vcn, (cluster, lcn) in enumerate(zip(chain(current), windows_clusters)):
        if cluster != lcn + 2:
            return None
        disk_page = disk_first + lcn * spc
        if previous != disk_page:
            contiguous = 0
        for k in range(spc):
            offset = vcn * cluster_bytes + k * PAGE
            if offset < file_offset:
                continue
            if (media_first_page + disk_page + k) % 512 == 0:
                contiguous = 0
                group_file, group_disk = offset, (disk_page + k) * 8
            elif not contiguous:
                continue
            contiguous += 1
            if contiguous == 512:
                return group_file, group_disk
        previous = disk_page + spc
    return None

class FileGroups:
    """Try whole groups only for this publisher's single private open file."""

    def __init__(self, path, root, total, receipt, record):
        self.path, self.root, self.total = path, root, total
        self.record = record
        self.stats = receipt['file_groups'] = dict(promoted=0, promoted_bytes=0, declines={},
                                                  allocation_seconds=0., proof_seconds=0., transfer_seconds=0.,
                                                  adjacent_reservations=[])
        self.geometry = self.names = None
        self.disabled = False

    def decline(self, reason):
        counts = self.stats['declines']
        counts[reason] = counts.get(reason, 0) + 1

    def supported(self, owner):
        from .native_group_transfer import _read_status, context, status
        try:
            raw, active, _, first, fence = _read_status(lambda: status(owner))
        except OSError as error:
            # The current OS may have a dirty volume or no eligible whole group.
            # Ordinary FAT writes still need their own live media credits.
            self.stats['status_error'] = str(error)
            self.decline('group-unavailable')
            return False
        stamp = context(_read_status(owner.media_state))
        if raw[16:80] != stamp[:64]:
            raise ValueError('Nano group status does not match the selected installation')
        if not 0 < fence < 0xffffffffffffffff or active not in (0, 4, 6):
            self.decline('missing-generation-or-idle-owner')
            return False
        self.first_page = first
        return True

    def reserve_adjacent(self, writer, count, offset, cluster, reserve, owner):
        from .native_group_transfer import context, status
        import os

        allocated_bytes = writer.allocation_bytes()
        if allocated_bytes < offset or allocated_bytes % cluster:
            raise ValueError('Unexpected native file allocation before contiguous reservation')
        allocated = allocated_bytes // cluster
        extra = count - allocated
        if not allocated or not 2 <= extra <= 512:
            return None
        before = owner.media_state()
        _, active, _, first_page, generation = status(owner)
        if active not in (0, 4, 6) or first_page != self.first_page or not generation:
            self.decline('adjacent-device-busy')
            return None
        old = writer.allocated_clusters(allocated + 1)
        if len(old) != allocated:
            self.stats['allocation_size_disagreement'] = dict(offset=offset, standard_clusters=allocated,
                                                              retrieved_clusters=len(old))
            self.decline('adjacent-file-extents-unavailable')
            return None
        at = offset // cluster
        if allocated > at and old[at:] != list(range(old[at], old[at] + allocated - at)):
            self.decline('adjacent-existing-file-run-is-fragmented')
            return False
        first = old[-1] + 1
        if first + extra > self.bpb['clusters'] or not free_bitmap_run(owner, first, extra):
            self.decline('adjacent-bitmap-unavailable-or-occupied')
            return None
        # FastFAT allocates against its live bitmap under the bitmap lock.
        # Record lagging on-disk FAT metadata here. The actual file chain in
        # both mirrors is mandatory after allocation, before the direct write.
        entries = first + 1, first + extra + 1
        fat_pages = range(entries[0] // (PAGE // 4), entries[1] // (PAGE // 4) + 1)
        prior_difference = None
        for page in fat_pages:
            fat = self.bpb['reserved'] + page
            a, b = (volume_page(owner, fat + mirror * self.bpb['fat_sectors']) for mirror in (0, 1))
            lo, hi = max(entries[0], page * (PAGE // 4)), min(entries[1] + 1, (page + 1) * (PAGE // 4))
            for entry in range(lo, hi):
                pos = entry * 4 % PAGE
                value = struct.unpack_from('<I', a, pos)[0] & 0x0fffffff
                second = struct.unpack_from('<I', b, pos)[0] & 0x0fffffff
                if (value != second or (entry == entries[0] and value < 0x0ffffff8) or
                        (entry != entries[0] and value)):
                    prior_difference = dict(entry=entry, predecessor=entries[0], mirror_values=[value, second],
                                            kernel_last_lcn=old[-1], allocated_clusters=allocated)
                    break
            if prior_difference is not None:
                break
        credit = owner.media_state()
        trim = writer._fat_pages(offset // cluster, allocated)
        need = reserve + 2 * (trim + 2 * len(fat_pages)) + 4
        if context(before) != context(credit) or writer.allocation_bytes() != allocated_bytes:
            self.decline('adjacent-device-or-file-changed')
            return None
        if min(credit['data_page_commits'], credit['head_page_commits']) < need:
            self.decline('adjacent-metadata-credit')
            return None
        _, active, _, first_page, checked = status(owner)
        if checked != generation or first_page != self.first_page or active not in (0, 4, 6):
            self.decline('adjacent-device-or-file-changed')
            return None
        writer._allocate(count * cluster)
        os.fsync(writer.fileno())
        after = owner.media_state()
        end = writer.allocated_clusters(count)
        matched = len(end) == count and end[:allocated] == old and end[allocated:] == list(range(first, first + extra))
        self.stats['adjacent_reservations'].append(dict(offset=offset, clusters=extra, matched=matched,
            prior_FAT_difference=prior_difference,
            data_before=credit['data_page_commits'], head_before=credit['head_page_commits'],
            data_after=after['data_page_commits'], head_after=after['head_page_commits']))
        if not matched:
            self.decline('adjacent-allocation-changed')
            return False
        return min(after['data_page_commits'], after['head_page_commits']) >= reserve + 8

    def try_write(self, writer, data, offset, cluster, reserve, owner, data_credit):
        """Return written bytes or the limit for an ordinary, WAL-admitted write."""
        import time
        from .native_group_transfer import context, _promote, status

        normal = (0, len(data))
        if self.disabled or not writer.exclusive:
            return normal
        remaining = self.total - offset
        pages = (remaining + PAGE - 1) // PAGE
        # Observed FAT and directory traffic used up to 12% extra DATA.
        # The ordinary writer still admits every write against both budgets.
        needed_data = pages + (pages + 7) // 8 + reserve
        if data_credit >= needed_data:
            self.stats['ordinary_tail'] = dict(bytes=remaining, available_data_pages=data_credit,
                                               estimated_data_pages=needed_data)
            self.disabled = True
            return normal
        if remaining < GROUP:
            return normal
        if self.geometry is None:
            self.names = short_names(self.path, self.root)
            boot = volume_page(owner, 0)
            bpb = _fat32_bpb(boot, owner.identity['partition_bytes'])
            base = ctypes.c_int64()
            returned = ctypes.c_uint32()
            if (not self.names or not bpb or bpb['bytes_per_sector'] != PAGE or
                    bpb['sectors_per_cluster'] * PAGE != cluster or not bpb['mirrored'] or bpb['fats'] != 2 or
                    owner.identity['partition_offset'] % PAGE or
                    f'{struct.unpack_from("<I", boot, 67)[0]:08X}' != owner.identity['volume_serial'] or
                    not owner.kernel.DeviceIoControl(owner.handle, 0x90234, None, 0, ctypes.byref(base), 8,
                                                     ctypes.byref(returned), None) or returned.value != 8 or
                    base.value != bpb['reserved'] + 2 * bpb['fat_sectors']):
                self.disabled = True
                self.decline('unverified-FAT-geometry')
                return normal
            self.geometry = self.first_page, owner.identity['partition_offset'] // PAGE + base.value
            self.bpb = bpb
        first, base = self.geometry
        at = offset // cluster
        needed = (offset + GROUP + cluster - 1) // cluster

        started = time.perf_counter()
        if not writer.reserve_clusters(at + 1, offset, cluster, reserve, owner):
            self.decline('allocation-credit')
            return normal
        mapped = writer.allocated_clusters(at + 1)
        if len(mapped) <= at:
            self.decline('missing-extent')
            return normal
        first_page = first + base + mapped[at] * (cluster // PAGE) + (offset % cluster) // PAGE
        lead = (-first_page % 512) * PAGE
        if lead or len(data) < GROUP:
            self.stats['allocation_seconds'] += time.perf_counter() - started
            return 0, min(len(data), lead) if lead else len(data)
        allocated = self.reserve_adjacent(writer, needed, offset, cluster, reserve, owner)
        if allocated is None:
            allocated = writer.reserve_clusters(needed, offset, cluster, reserve, owner)
        self.stats['allocation_seconds'] += time.perf_counter() - started
        if not allocated:
            self.decline('allocation-credit')
            return normal

        started = time.perf_counter()
        # The exclusive file handle keeps Windows' file identity stable. The
        # device generation fences the independent on-disk allocation proof.
        before = owner.media_state()
        if min(before['data_page_commits'], before['head_page_commits']) < reserve + 8:
            self.decline('file-metadata-credit')
            return normal
        stamp = context(before)
        _, active, _, current_first, generation = status(owner)
        if active not in (0, 4, 6) or current_first != first or not generation:
            self.decline('device-busy')
            return normal
        mapped = writer.allocated_clusters(needed)
        try:
            found = allocation_group(lambda lba: volume_page(owner, lba), owner.identity, self.names,
                                     offset, mapped, offset, first)
        except ValueError:
            if status(owner)[4] != generation:
                self.decline('FAT-changed-during-proof')
                return normal
            raise
        if found is None or found[0] != offset:
            self.decline('fragmented-or-unconfirmed-file')
            return normal
        raw, active, _, current_first, checked = status(owner)
        if (active not in (0, 4, 6) or current_first != first or checked != generation or
                writer.allocated_clusters(needed) != mapped or context(owner.media_state()) != stamp):
            self.decline('file-or-device-changed')
            return normal
        self.stats['proof_seconds'] += time.perf_counter() - started
        started = time.perf_counter()
        owner._file_group = (writer, stamp, generation, found)
        try:
            result = _promote(owner, data[:GROUP], self.record)
        finally:
            owner._file_group = None
        self.stats['transfer_seconds'] += time.perf_counter() - started
        if not result:
            self.decline('device-declined')
            return normal
        self.stats['promoted'] += 1
        self.stats['promoted_bytes'] += GROUP
        return writer.write_promoted(data[:GROUP], offset, owner, reserve), len(data)
