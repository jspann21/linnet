"""Bounded, synchronous writes to an unpublished file on native Nano FAT32."""
import ctypes
import mmap
import os
import struct


PAGE = 4096
GROUP = 32768
FILE_FLAG_NO_BUFFERING = 0x20000000
FILE_ALLOCATION_INFO = 5
FSCTL_GET_RETRIEVAL_POINTERS = 0x90073


class NativeWindowsWriter:
    """Keep one FAT allocation alive while separate noncached writes retire."""

    def __init__(self, path, create, *, exclusive=False):
        import msvcrt
        self.kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        open_file = self.kernel.CreateFileW
        open_file.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32,
                              ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
        open_file.restype = ctypes.c_void_p
        self.kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        self.kernel.SetFileInformationByHandle.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
        self.kernel.DeviceIoControl.argtypes = [
            ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
            ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
        # The file is new or this transfer's verified prefix. Allow readback
        # while preventing another writer from changing the observed extents.
        self.exclusive = exclusive
        handle = open_file(str(path), 0xc0000000, 0 if exclusive else 1, None, 1 if create else 3,
                           FILE_FLAG_NO_BUFFERING | 0x80, None)
        if handle == ctypes.c_void_p(-1).value:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            fd = msvcrt.open_osfhandle(handle, os.O_RDWR | os.O_BINARY)
        except BaseException:
            self.kernel.CloseHandle(handle)
            raise
        try:
            self.file = os.fdopen(fd, 'r+b', buffering=0)
        except BaseException:
            os.close(fd)
            raise
        self.handle = handle

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.file.close()

    def fileno(self):
        return self.file.fileno()

    def verify_window(self, data, offset):
        """Read the flushed checkpoint through this same noncached handle."""
        self.verify_prefix(data, offset, offset + len(data))

    def verify_prefix(self, data, offset, file_bytes):
        """Check a range of an unchanged prefix without reopening its cache."""
        size = len(data)
        if not size or offset < 0 or offset % PAGE or size % PAGE or offset + size > file_bytes:
            raise ValueError('Native direct readback requires a bounded sector range')
        if os.fstat(self.fileno()).st_size != file_bytes:
            raise RuntimeError('Native file length changed before readback')
        with mmap.mmap(-1, size) as aligned:
            self.file.seek(offset)
            with memoryview(aligned) as view:
                # Equal lengths leave only offset zero as a possible match.
                if self.file.readinto(view) != size or aligned.find(data, 0) != 0:
                    raise OSError('Native copy checkpoint readback differs')

    def _allocate(self, end):
        size = ctypes.c_int64(end)
        if not self.kernel.SetFileInformationByHandle(
                self.handle, FILE_ALLOCATION_INFO, ctypes.byref(size), ctypes.sizeof(size)):
            raise ctypes.WinError(ctypes.get_last_error())

    def allocation_bytes(self):
        query = self.kernel.GetFileInformationByHandleEx
        query.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
        standard = ctypes.create_string_buffer(24)
        if not query(self.handle, 1, standard, len(standard)):  # FileStandardInfo
            raise ctypes.WinError(ctypes.get_last_error())
        return struct.unpack_from('<q', standard)[0]

    def reserve_clusters(self, count, offset, cluster, reserve, owner):
        size = self.allocation_bytes()
        if size < offset or size % cluster:
            raise ValueError('Invalid Windows file allocation')
        allocated = initial = size // cluster
        first = offset // cluster
        while allocated < count:
            credit = owner.media_state()
            free = min(credit['data_page_commits'], credit['head_page_commits'])
            trim = self._fat_pages(first, allocated) if allocated > first else 0
            # Retain enough to close unexpectedly, even if every added
            # cluster dirties a different sector in both FAT mirrors.
            step = min(count - allocated, (free - reserve - 2 * trim - 12) // 4)
            if step <= 0:
                break
            self._allocate((allocated + step) * cluster)
            allocated += step
            if self._fat_pages(first, allocated) > reserve - 16 - cluster // PAGE:
                self._allocate(offset)
                os.fsync(self.fileno())
                return False
        if allocated != initial:
            os.fsync(self.fileno())
        return allocated >= count

    def _fat_pages(self, first, end):
        """Bound dirty sectors in both FATs, including the previous chain link."""
        # first/end are volume-cluster indices within the file (VCNs).
        # FAT32 entries 0 and 1 precede the data clusters numbered by Windows.
        first = max(0, first - 1)
        fallback = 2 * (end - first)
        if end - first == 1:
            # One FAT32 entry touches one sector in each mirror at any LCN.
            return fallback
        query = ctypes.c_int64(first)
        buf = ctypes.create_string_buffer(16 + 16 * (end - first))
        returned = ctypes.c_uint32()
        if not self.kernel.DeviceIoControl(self.handle, FSCTL_GET_RETRIEVAL_POINTERS, ctypes.byref(query), 8,
                                           buf, len(buf), ctypes.byref(returned), None):
            return fallback
        raw = buf.raw[:returned.value]
        if len(raw) < 16:
            return fallback
        count, start = struct.unpack_from('<I4xq', raw)
        if not 0 <= start <= first or len(raw) < 16 + count * 16:
            return fallback
        sectors = 0
        for index in range(count):
            following, lcn = struct.unpack_from('<qq', raw, 16 + index * 16)
            if following <= start or lcn < 0:
                return fallback
            lo, hi = max(first, start), min(end, following)
            if hi > lo:
                first_sector = (2 + lcn + lo - start) // (PAGE // 4)
                last_sector = (2 + lcn + hi - 1 - start) // (PAGE // 4)
                # Trimming can visit each run separately, including two
                # noncontiguous runs whose FAT entries occupy the same page.
                sectors += last_sector - first_sector + 1
            if following >= end:
                return 2 * sectors
            start = following
        return fallback

    def allocated_clusters(self, count):
        """Read the VCN-to-LCN map of this live file, including reserved allocation."""
        if not 0 < count <= 0x100000:
            return ()
        requested = ctypes.c_int64(0)
        # One entry per cluster bounds a fully fragmented FAT file.
        buf = ctypes.create_string_buffer(16 + 16 * min(4096, count))
        returned = ctypes.c_uint32()
        ok = self.kernel.DeviceIoControl(self.handle, FSCTL_GET_RETRIEVAL_POINTERS, ctypes.byref(requested), 8,
                                         buf, len(buf), ctypes.byref(returned), None)
        if not ok and ctypes.get_last_error() != 234:  # ERROR_MORE_DATA still contains complete runs
            return ()
        raw = buf.raw[:returned.value]
        if len(raw) < 16:
            return ()
        runs, start = struct.unpack_from('<I4xq', raw)
        if start or len(raw) < 16 + runs * 16:
            return ()
        mapped = []
        for i in range(runs):
            following, lcn = struct.unpack_from('<qq', raw, 16 + 16 * i)
            if following <= start or lcn < 0:
                return ()
            mapped.extend(range(lcn, lcn + min(following, count) - start))
            if following >= count:
                return mapped
            start = following
        return mapped

    def write_promoted(self, data, offset, owner, reserve):
        """Extend EOF normally after the retained device has verified this exact group."""
        from .native_group_transfer import _read_status
        if not self.exclusive or len(data) != 2097152 or os.fstat(self.fileno()).st_size != offset:
            raise RuntimeError('Native group lost its private file or verified prefix')
        with mmap.mmap(-1, len(data)) as aligned:
            aligned[:] = data
            self.file.seek(offset)
            written = 0
            while written < len(data):
                live = _read_status(owner.media_state)
                free = min(live['data_page_commits'], live['head_page_commits']) - reserve
                if free <= 0:
                    break
                # An intervening reset or write to this same range can retire
                # the device's duplicate witness. Bound each normal write even
                # if all its pages unexpectedly fall back to the WAL.
                size = min(len(data) - written, free * PAGE)
                with memoryview(aligned)[written:written + size] as view:
                    if self.file.write(view) != size:
                        raise OSError('Short write while extending the promoted native file')
                written += size
        if not written or os.fstat(self.fileno()).st_size != offset + written:
            raise OSError('Native group did not extend its private file')
        return written

    def write_window(self, data, offset, cluster, reserve, owner):
        """Append paid sectors directly, without speculative FAT allocation.

        Reserve both a possible allocation-zero pass and the payload, both
        FAT mirrors, and pending directory/FSInfo writes. After each completed
        noncached write, retrieval pointers describe the written file prefix;
        an incomplete query conservatively ends this window after progress.
        """
        limit = len(data)
        if (not limit or offset < 0 or offset % PAGE or limit % PAGE or
                cluster < PAGE or cluster > GROUP or cluster & (cluster - 1)):
            raise ValueError('Native direct writes require whole sectors and bounded FAT clusters')
        if os.fstat(self.fileno()).st_size != offset:
            raise RuntimeError('Native file changed before the direct write')
        minimum_fixed = 16 + cluster // PAGE
        fixed_pages = reserve
        if minimum_fixed > reserve:
            raise ValueError('Native FAT geometry exceeds the admitted directory reserve')
        first_cluster = offset // cluster
        written = fat = 0
        with mmap.mmap(-1, limit) as aligned:
            aligned[:] = data
            while written < limit:
                state = owner.media_state()
                if (not state['ready'] or not state['budget_valid'] or
                        state.get('unsafe') or state.get('error')):
                    raise RuntimeError('Native copy lost its admitted storage owner')
                available = min(state['data_page_commits'], state['head_page_commits'])
                position = offset + written
                lo, hi = 0, (limit - written) // PAGE
                while lo < hi:
                    pages = (lo + hi + 1) // 2
                    clusters = (position % cluster + pages * PAGE + cluster - 1) // cluster
                    allocation = clusters * (cluster // PAGE)
                    needed = pages + allocation + 2 * (clusters + 1) + fixed_pages + fat
                    if needed <= available:
                        lo = pages
                    else:
                        hi = pages - 1
                size = lo * PAGE
                if not size:
                    break
                self.file.seek(position)
                with memoryview(aligned)[written:written + size] as view:
                    if self.file.write(view) != size:
                        raise OSError('Native direct write was short')
                written += size
                if os.fstat(self.fileno()).st_size != offset + written:
                    raise RuntimeError('Native file length changed during the write')
                if written < limit:
                    # The next subwrite needs the FAT bound for this actual EOF.
                    fat = self._fat_pages(first_cluster, (offset + written + cluster - 1) // cluster)
        if not written:
            raise RuntimeError('Native copy could not advance within its observed credits')
        return written
