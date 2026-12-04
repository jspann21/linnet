"""Checkpointed file copies for the exclusive native Nano MSC owner."""
import hashlib
import json
import os
from contextlib import ExitStack, contextmanager, nullcontext
from functools import partial
from pathlib import Path
import uuid
import time


def uses_nand_journal(identity):
    """Select the Nano writer from the mounted disk's verified USB identity."""
    if not identity:
        return False
    native = identity.get('native_target_id')
    detected = identity.get('target_id')
    if detected and native != detected and 'nano4g-n58s' in (native, detected):
        raise ValueError('Nano media writes require its confirmed Linnet Disk Mode volume')
    return native == 'nano4g-n58s'


def reserve_write_pages(identity, payload_pages=0, metadata_pages=32, *, refill_ahead=True):
    """Admit bounded FAT writes and optionally refill for subsequent work."""
    if not uses_nand_journal(identity):
        return
    from .publish import _host_receipts
    from tools.studio.nano4_native_msc import diagnostic_state, maintain
    need = payload_pages + metadata_pages
    heads = min(64, (payload_pages + 3) // 4 + metadata_pages)
    state = diagnostic_state(identity)
    if not state['ready'] or not state['budget_valid'] or state['unsafe'] or state['error']:
        raise OSError('Nano storage is unavailable for publication')
    if state['data_page_commits'] >= need and state['head_page_commits'] >= heads:
        return
    journal = _host_receipts(identity) / ('publication-space-' + uuid.uuid4().hex + '.json')
    refill_goal = max(512, need) if refill_ahead else None
    receipt = maintain(identity, need, journal, minimum_head_pages=heads, refill_goal=refill_goal)
    if not receipt['passed']:
        raise OSError('Nano storage could not reserve the publication space')


def _allocation_unit_bytes(root, sector_bytes):
    if os.name != 'nt' or sector_bytes not in (512, 2048, 4096):
        return 0
    import ctypes
    query = ctypes.WinDLL('kernel32', use_last_error=True).GetDiskFreeSpaceW
    query.argtypes = [ctypes.c_wchar_p] + [ctypes.POINTER(ctypes.c_uint32)] * 4
    query.restype = ctypes.c_int
    fields = [ctypes.c_uint32() for _ in range(4)]
    if not query(str(root), *(ctypes.byref(field) for field in fields)):
        return 0
    sectors, reported = fields[0].value, fields[1].value
    if reported != sector_bytes or not 1 <= sectors <= 128 or sectors & (sectors - 1):
        return 0
    return sectors * reported


@contextmanager
def verified_copies(identity, root, guard, *, progress=None):
    """Verify the system images once around a group of unpublished files."""
    from .publish import _copy_verified, _write_receipt

    if not uses_nand_journal(identity):
        yield partial(_copy_verified, root=root, guard=guard)
        return

    completed = []
    with ExitStack() as stack:
        session = None

        def write_native(source, destination, item, root, guard, identity):
            nonlocal session
            if session is None:
                from tools.studio.nano4_native_msc import TransferSession
                session = stack.enter_context(TransferSession(identity))
            return copy_verified(source, destination, item, root, guard, identity,
                                 batch=(session, completed), **({"progress": progress} if progress is not None else {}))

        def copy(source, destination, item):
            return _copy_verified(source, destination, item, root, guard,
                                  native_identity=identity, native_writer=write_native)

        yield copy

    # The final system-image check succeeded. If a write or the session exit
    # failed, its files retain incomplete receipts and cannot be published here.
    for journal in completed:
        state = json.loads(journal.read_bytes())
        if state['phase'] != 'awaiting-batch-verification' or state['passed']:
            raise RuntimeError('Native copy receipt changed before batch completion')
        state.update(phase='complete', passed=True)
        _write_receipt(journal, state)


def copy_addition(source, temporary, suffix, root, identity, cache, checkpoint, record,
                  candidate, report, owned_temporaries, *, progress=None, publication_stamps=None):
    """Keep the exact host bytes if the Nano copy needs inspection."""
    prepared = Path(cache) / ('native-import-' + uuid.uuid4().hex + '.bin')
    digest = hashlib.sha256()
    with prepared.open('xb') as writer:
        owned_temporaries.append((prepared, Path(cache)))
        with source.open('rb') as reader:
            while chunk := reader.read(1024 * 1024):
                checkpoint()
                if writer.write(chunk) != len(chunk):
                    raise OSError('Short host preparation write')
                digest.update(chunk)
        if suffix:
            if writer.write(suffix) != len(suffix):
                raise OSError('Short host seek-data write')
            digest.update(suffix)
        writer.flush(); os.fsync(writer.fileno())
    item = dict(bytes=prepared.stat().st_size, sha256=digest.hexdigest())
    candidate.update(prepared_source=str(prepared), **item)
    record()
    # An interrupted maintenance operation can still own the Nano. Neither
    # this file nor its exact host source belongs to generic failure cleanup.
    owned_temporaries.remove((prepared, Path(cache)))
    try:
        copy_verified(prepared, temporary, item, root, checkpoint, identity, publication_stamps=publication_stamps,
                      **({"progress": progress} if progress is not None else {}))
    except BaseException as error:
        for path in (prepared, temporary):
            report['cleanup']['retained'].append(dict(path=str(path), reason=str(error)))
        record()
        raise
    owned_temporaries.append((prepared, Path(cache)))
    return item['sha256'], item['bytes']


def write_state_bank(path, data, guard, identity, *, progress=None):
    from .publish import _host_receipts, _plain
    root = Path(identity['root']).resolve(strict=True)
    _plain(path, root)
    # The copy journal names this immutable source. An uncertain operation
    # keeps it beside that journal rather than losing it with a temp directory.
    source = _host_receipts(identity) / ('native-state-' + uuid.uuid4().hex + '.bin')
    with source.open('xb') as writer:
        if writer.write(data) != len(data):
            raise OSError('Short host state-bank preparation write')
        writer.flush()
        os.fsync(writer.fileno())
    item = dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    copy_verified(source, path, item, root, guard, identity,
                  **({"progress": progress} if progress is not None else {}))
    guard()
    source.unlink()


def copy_verified(source, destination, item, root, guard, identity, *, batch=None, progress=None,
                  publication_stamps=None):
    from .publish import _plain, _hash, _host_receipts, _write_receipt
    from tools.studio.nano4_native_msc import maintain, TransferSession, VolumeOwner
    if publication_stamps is not None and batch is not None:
        raise ValueError('Publication readback requires a completed transfer session')
    source, destination, root = Path(source), Path(destination), Path(root)
    _plain(source, Path(source.anchor)); _plain(destination, root)
    if not uses_nand_journal(identity) or destination.exists():
        raise ValueError('Select a new file on the guarded native Nano')
    if source == destination or not 0 <= item['bytes'] <= 0xffffffff:
        raise ValueError('Invalid native copy bounds')
    stamp = source.stat()
    fingerprint = (stamp.st_size, stamp.st_mtime_ns, stamp.st_ctime_ns, stamp.st_ino)
    if stamp.st_size != item['bytes']:
        raise ValueError('Native copy source size changed')
    bulk = item['bytes'] >= 1024*1024
    # Retain space for FAT mirrors, directory updates and FSINFO even if
    # Windows sends every payload page as a separate write.
    page_bytes = 4096
    filesystem_reserve = 32
    transfer_bytes = 32 * 1024
    admission_bytes = 128 * 1024 if item['bytes'] >= 1024 * 1024 else transfer_bytes
    checkpoint_bytes = 256 * 1024
    timings = dict(maintenance=0., source_read=0., write=0., flush=0.,
                   readback=0., prefix_readback=0., full_hash=0., guard=0., journal=0.)
    started = time.perf_counter()
    original_guard = guard
    def guard():
        before = time.perf_counter()
        try:
            return original_guard()
        finally:
            timings['guard'] += time.perf_counter() - before
    token = uuid.uuid4().hex
    journal = _host_receipts(identity)/('native-copy-'+token+'.json')
    initial_required = (min(admission_bytes, item['bytes']) + page_bytes - 1) // page_bytes + filesystem_reserve
    state = dict(format='linnet-n58-native-copy-v2', passed=False, phase='preflight',
                 source=str(source), destination=str(destination),
                 expected=dict(bytes=item['bytes'], sha256=item['sha256']),
                 prefix_bytes=0, prefix_sha256=hashlib.sha256().hexdigest(),
                 automatic_mutation_replay=False, maintenance=[], maintenance_goal_pages=initial_required, maintenance_minimum_policy='payload-plus-filesystem-reserve', maintenance_refill_pages=2048 if bulk else None, maintenance_tail_bytes=admission_bytes,
                 checkpoint_bytes=checkpoint_bytes, filesystem_reserve_pages=filesystem_reserve,
                 timing_seconds=timings, maintenance_readback='first-and-last-checkpoint',
                 completion_readback='full-file-SHA256',
                 system_image_checks='transfer-entry-and-exit' if batch is None else 'batch-entry-and-exit')
    def record(phase, **values):
        before = time.perf_counter()
        state['elapsed_seconds'] = time.perf_counter() - started
        state.update(phase=phase, **values); _write_receipt(journal, state)
        timings['journal'] += time.perf_counter() - before
        if progress is not None:
            if phase == 'preflight':
                progress('Preparing the Nano copy...')
            elif phase == 'maintenance-window-attempted':
                progress('Checking Nano storage space...')
            elif phase == 'checkpoint-verified':
                progress(f"Copied {state['prefix_bytes']:,} of {item['bytes']:,} bytes")
            elif phase == 'verifying-complete-file':
                progress('Verifying the complete copied file...')
    def unchanged():
        info = source.stat()
        if fingerprint != (info.st_size, info.st_mtime_ns, info.st_ctime_ns, info.st_ino):
            raise RuntimeError('Native copy source changed; preserving destination')
    record('preflight')
    hasher = hashlib.sha256(); offset = 0
    try:
        with ExitStack() as session, ExitStack() as handles:
            transfer = session.enter_context(TransferSession(identity) if batch is None else nullcontext(batch[0]))
            identity=transfer.identity
            cluster_bytes = _allocation_unit_bytes(root, identity.get('sector_bytes'))
            state['allocation_unit_bytes'] = cluster_bytes
            direct = (identity.get('filesystem') == 'FAT32' and
                      identity.get('sector_bytes') == page_bytes and page_bytes <= cluster_bytes <= transfer_bytes and
                      item['bytes'] >= checkpoint_bytes)
            if direct:
                from .native_windows_writer import NativeWindowsWriter
                state['checkpoint_bytes'] = 2 * 1024 * 1024
                state['maintenance_readback'] = 'first-and-last-256-KiB-via-same-noncached-handle'
                state['pending_write_policy'] = 'noncached-EOF-extensions-with-live-credits-and-FAT-reserve'
                state['checkpoint_readback'] = 'same-noncached-handle'
            groups = None
            if direct and publication_stamps is not None and item['bytes'] >= 2 * 1024 * 1024:
                from .native_file_extents import FileGroups
                groups = FileGroups(destination, root, item['bytes'], state, record)
                with VolumeOwner(identity, transfer=transfer) as owner:
                    if not groups.supported(owner):
                        groups = None
            writer_options = {'exclusive': True} if groups is not None else {}
            writer = None
            pending_payload = b''
            first_sample = last_sample = b''
            def close_writer():
                nonlocal writer
                handles.close()
                writer = None
            while offset < item['bytes'] or not destination.exists():
                guard(); unchanged()
                wanted = min(checkpoint_bytes if cluster_bytes else admission_bytes, item['bytes']-offset)
                use_direct = direct and item['bytes'] - offset >= transfer_bytes and offset % page_bytes == 0
                if use_direct:
                    wanted = min(state['checkpoint_bytes'], item['bytes'] - offset)
                    wanted -= wanted % page_bytes
                required = (min(wanted, admission_bytes) + page_bytes - 1) // page_bytes + filesystem_reserve
                minimum_head = min(required, filesystem_reserve + transfer_bytes // page_bytes)
                if use_direct:
                    # The first allocation can dirty one entry in each FAT
                    # per cluster before any payload is submitted.
                    metadata = 2 * ((transfer_bytes + cluster_bytes - 1) // cluster_bytes + 1)
                    minimum_head = min(64, minimum_head + metadata)
                    required = max(required, minimum_head, filesystem_reserve + cluster_bytes // page_bytes + 12)
                window = journal.with_name('native-window-'+token+'-'+str(offset)+'.json')
                record('maintenance-window-attempted', window=str(window), maintenance_goal_pages=required)
                # Batch reclamation up to the unwritten payload and the
                # same FAT reserve used to admit a checkpoint.
                refill_goal = None
                remaining = item['bytes'] - offset
                if bulk and remaining > admission_bytes:
                    remaining_pages = (remaining + page_bytes - 1) // page_bytes
                    refill_goal = min(2048, remaining_pages + filesystem_reserve)
                before = time.perf_counter()
                try:
                    open_file = {'close_open_file': close_writer} if writer is not None else {}
                    outcome = maintain(identity, required, window, transfer=transfer,
                                       refill_goal=refill_goal, minimum_head_pages=minimum_head, **open_file,
                                       **({'progress': progress} if progress is not None else {}))
                finally:
                    timings['maintenance'] += time.perf_counter() - before
                state['maintenance'].append(str(window))
                admitted = outcome['after']
                if (not outcome['passed'] or not admitted['budget_valid'] or
                        admitted['data_page_commits'] < required or
                        admitted['head_page_commits'] < minimum_head):
                    raise RuntimeError('Native copy checkpoint exceeds the admitted storage budget')
                # One flush can cover more payload when both live budgets have
                # room. Keep the FAT reserve even on one-HEAD-per-page writes.
                available_pages = min(admitted['data_page_commits'], admitted['head_page_commits'])
                available_bytes = (available_pages - filesystem_reserve) * page_bytes
                if not use_direct and wanted > available_bytes:
                    wanted = (available_bytes // transfer_bytes) * transfer_bytes
                if not use_direct and wanted > admission_bytes:
                    cluster_offset = offset % cluster_bytes
                    baseline_clusters = (cluster_offset + admission_bytes + cluster_bytes - 1) // cluster_bytes
                    while wanted > admission_bytes:
                        clusters = (cluster_offset + wanted + cluster_bytes - 1) // cluster_bytes
                        # In fragmented space each extra cluster can dirty a
                        # different page in both FAT mirrors.
                        pages = (wanted + page_bytes - 1) // page_bytes
                        if pages + filesystem_reserve + 2 * (clusters - baseline_clusters) <= available_pages:
                            break
                        wanted = ((wanted - 1) // transfer_bytes) * transfer_bytes
                guard(); unchanged(); _plain(destination, root)
                if offset:
                    size = os.fstat(writer.fileno()).st_size if writer is not None else destination.stat().st_size
                    if size != offset:
                        raise RuntimeError('Native copy durable prefix length changed')
                    if outcome['request_sent']:
                        # Native maintenance preserves the logical namespace.
                        # Check its first/latest written ranges now; verify the
                        # complete file before the publisher can select it.
                        prefix_started = time.perf_counter()
                        if use_direct and writer is None:
                            writer = handles.enter_context(NativeWindowsWriter(destination, False, **writer_options))
                        # Compare against the bytes verified before maintenance.
                        if offset <= 2 * checkpoint_bytes:
                            overlap = len(first_sample) + len(last_sample) - offset
                            ranges = ((0, first_sample + last_sample[overlap:]),)
                        else:
                            ranges = ((0, first_sample), (offset - len(last_sample), last_sample))
                        for start, expected in ranges:
                            if use_direct:
                                writer.verify_prefix(expected, start, offset)
                            else:
                                with destination.open('rb') as sample:
                                    sample.seek(start);observed=sample.read(len(expected))
                                if observed!=expected:
                                    raise RuntimeError('Native copy prefix differs after maintenance')
                        timings['prefix_readback'] += time.perf_counter() - prefix_started
                elif destination.exists():
                    raise RuntimeError('Native copy destination appeared during admission')
                before = time.perf_counter()
                # A direct writer can consume only part of a checkpoint. Keep the
                # unused source bytes in memory and close the file before maintenance.
                missing = wanted - len(pending_payload)
                if missing > 0:
                    with source.open('rb') as reader:
                        reader.seek(offset + len(pending_payload))
                        new_bytes = reader.read(missing)
                    if len(new_bytes) != missing:
                        raise OSError('Native copy source ended early')
                    pending_payload += new_bytes
                chunk = pending_payload[:wanted]
                timings['source_read'] += time.perf_counter() - before
                record('writing-checkpoint', pending_offset=offset, pending_bytes=len(chunk))
                # FileIO has no dirty Python buffer to replay on close. Keep
                # the flushed file open between read-only credit observations.
                if writer is None:
                    handle = (NativeWindowsWriter(destination, offset == 0, **writer_options) if use_direct else
                              destination.open('xb' if offset == 0 else 'r+b', buffering=0))
                    writer = handles.enter_context(handle)
                before = time.perf_counter()
                if use_direct:
                    with VolumeOwner(identity, transfer=transfer) as owner:
                        count, limit = (groups.try_write(writer, chunk, offset, cluster_bytes, filesystem_reserve,
                                                        owner, admitted['data_page_commits'])
                                        if groups is not None else (0, len(chunk)))
                        if not count:
                            count = writer.write_window(chunk[:limit], offset, cluster_bytes, filesystem_reserve, owner)
                    chunk = chunk[:count]
                else:
                    writer.seek(offset)
                    if writer.write(chunk) != len(chunk):
                        raise OSError('Native copy checkpoint was short')
                pending_payload = pending_payload[len(chunk):]
                timings['write'] += time.perf_counter() - before
                before = time.perf_counter()
                os.fsync(writer.fileno())
                timings['flush'] += time.perf_counter() - before
                guard(); _plain(destination, root)
                hasher.update(chunk)
                if offset + len(chunk) == item['bytes']:
                    close_writer()
                    offset += len(chunk)
                    break
                before = time.perf_counter()
                if use_direct:
                    writer.verify_window(chunk, offset)
                else:
                    with destination.open('rb') as reader:
                        reader.seek(offset)
                        if reader.read(len(chunk)) != chunk or os.fstat(reader.fileno()).st_size != offset+len(chunk):
                            raise OSError('Native copy checkpoint readback differs')
                timings['readback'] += time.perf_counter() - before
                if len(first_sample) < checkpoint_bytes:
                    first_sample += chunk[:checkpoint_bytes - len(first_sample)]
                if len(chunk) >= checkpoint_bytes:
                    last_sample = chunk[-checkpoint_bytes:]
                else:
                    last_sample = last_sample[len(chunk) - checkpoint_bytes:] + chunk
                if (not cluster_bytes or
                        use_direct and item['bytes'] - offset - len(chunk) < transfer_bytes):
                    close_writer()
                offset += len(chunk)
                record('checkpoint-verified', prefix_bytes=offset, prefix_sha256=hasher.hexdigest())
            guard(); unchanged()
            record('verifying-complete-file', written_bytes=offset)
            hash_options = {}
            if publication_stamps is not None:
                from .host_state import file_stamp
                # The final checkpoint closed its writer. Verify the import
                # after the session's locked flush and system-image check.
                session.close()
                guard(); unchanged(); _plain(destination, root)
                stamp = file_stamp(destination.stat())
                hash_options['progress'] = lambda _current, _total: guard()
            before = time.perf_counter()
            if (offset != item['bytes'] or hasher.hexdigest() != item['sha256'] or
                    _hash(destination, offset, **hash_options) != item['sha256']):
                raise OSError('Native copy failed complete readback')
            if publication_stamps is not None:
                if file_stamp(destination.stat()) != stamp:
                    raise OSError('Native copy changed during publication readback')
                publication_stamps[destination] = stamp
            timings['full_hash'] += time.perf_counter() - before
            record('checkpoint-verified', prefix_bytes=offset, prefix_sha256=hasher.hexdigest())
        if batch is None:
            record('complete', passed=True)
        else:
            record('awaiting-batch-verification')
            batch[1].append(journal)
        return True
    except BaseException as error:
        record('inspection-required', error_type=type(error).__name__, error=str(error))
        raise
