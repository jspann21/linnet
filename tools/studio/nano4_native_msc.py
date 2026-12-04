"""Bounded native Nano queries and exclusive maintenance through Windows storage."""
import ctypes
import os
import re
import zlib


class VolumeOwner:
    """Retain one Windows class handle and optional exclusive volume lock.

    All Nano files must be closed before taking the lock. An unlocked class
    handle can observe credits while a flushed file stays open. Only a locked
    handle can send BEGIN, and it stays locked through every maintenance poll.
    """
    def __init__(self, identity, *, locked=False, diagnostic_only=False, transfer=None):
        if os.name != 'nt' or type(locked) is not bool or type(diagnostic_only) is not bool:
            raise ValueError('Select a Windows native Nano volume owner')
        from tools.content.guard import guard_volume
        from tools.studio.nano4_native_media import require
        # Publishers deliberately re-read the raw Windows storage identity.
        # Enrich missing target/USB fields through the same independently
        # verified device detector used by Media Manager, before admission.
        if identity.get('target_id') not in (None, 'nano4g-n58s'):
            raise ValueError('Select the native Nano target')
        if transfer is not None:
            if not isinstance(transfer,TransferSession):raise ValueError('Invalid native transfer session')
            transfer._bind(identity,diagnostic_only)
        if transfer is None and identity.get('native_target_id') == 'nano4g-n58s' and (
                not identity.get('target_id') or not identity.get('linnet_usb_serial')):
            from tools.content.media_volume import _identify
            from tools.content.publish import _same_target
            current = _identify(identity)
            _same_target(identity, current)
            for key in ('target_id', 'linnet_usb_serial'):
                if identity.get(key) is not None and identity[key] != current[key]:
                    raise ValueError('Native Nano identity changed during target detection')
            identity = current
        if diagnostic_only:
            from tools.studio.nano4_native_media import diagnostic_binding
            self.proof = diagnostic_binding(identity)
        else:self.proof = dict(transfer._proof) if transfer is not None else require(identity)
        self.transfer=transfer
        self.diagnostic_only = diagnostic_only
        if diagnostic_only:
            from tools.inspect.windows_pnp import usb_parent
            if usb_parent(identity['pnp_id']) != identity['usb_pnp_id']:
                raise ValueError('Diagnostic Nano USB identity changed')
        else:guard_volume(identity)
        drive = identity.get('drive', '')
        if not re.fullmatch('[A-Za-z]:', drive):
            raise ValueError('Select the guarded mounted Nano volume')
        self.identity, self.locked, self.acquired = identity, locked, False
        self.handle = None
        self.dismounted = self.eject_attempted = False
        self._reclaim_restart_token = None
        self._reclaim_restart_sent = False
        self.kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32,
                                            ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
        self.kernel.CreateFileW.restype = ctypes.c_void_p
        self.kernel.DeviceIoControl.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p,
                                                ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
                                                ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
        self.kernel.DeviceIoControl.restype = ctypes.c_int
        self.kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        self.kernel.CloseHandle.restype = ctypes.c_int

    def __enter__(self):
        if self.transfer is not None:self.transfer._open(self)
        try:
            self.handle = self.kernel.CreateFileW('\\\\.\\' + self.identity['drive'], 0xc0000000, 3, None, 3, 0, None)
            if self.handle == ctypes.c_void_p(-1).value:
                self.handle = None
                raise ctypes.WinError(ctypes.get_last_error())
            if self.locked:
                try:
                    # Windows can retain a short-lived filesystem owner after
                    # discovery or CHKDSK. Wait only for this admission lock;
                    # no SCSI query or maintenance request has been sent yet.
                    import time
                    deadline = time.monotonic() + 15
                    while True:
                        try:
                            self._control(0x90018)
                            break
                        except OSError as error:
                            if getattr(error, 'winerror', None) not in (5, 32, 33):
                                raise
                            if time.monotonic() >= deadline:
                                raise OSError(error.errno,
                                    'Windows is still using your Nano. Close any files or folders open on it, then try again.',
                                    None, error.winerror) from error
                            time.sleep(.25)
                    self.acquired = True
                except BaseException:
                    self.kernel.CloseHandle(self.handle); self.handle = None
                    raise
            return self
        except BaseException:
            if self.transfer is not None:self.transfer._release(self)
            raise

    def _control(self, code):
        count = ctypes.c_uint32()
        if not self.kernel.DeviceIoControl(self.handle, code, None, 0, None, 0, ctypes.byref(count), None):
            raise ctypes.WinError(ctypes.get_last_error())

    def dismount(self):
        if not self.acquired or self.diagnostic_only or self.transfer is not None or self.dismounted:
            raise ValueError('Dismount requires the exclusive native maintenance owner')
        # Even an uncertain return must not trigger a volume-path check that
        # could remount the filesystem before the retained request is inspected.
        self.dismounted = True
        self._control(0x90020)

    def eject(self):
        if not self.acquired or not self.dismounted or self.eject_attempted:
            raise ValueError('Eject requires this same dismounted maintenance owner')
        self.eject_attempted = True
        self._control(0x2d4808)

    def __exit__(self, kind, value, traceback):
        try:
            try:
                if self.acquired and not self.eject_attempted:
                    self._control(0x9001c)
            finally:
                self.acquired = False
                if self.handle is not None:
                    self.kernel.CloseHandle(self.handle); self.handle = None
            if kind is None and not self.dismounted:
                if self.diagnostic_only:
                    from tools.inspect.windows_pnp import usb_parent
                    if usb_parent(self.identity['pnp_id']) != self.identity['usb_pnp_id']:
                        raise ValueError('Diagnostic Nano USB identity changed')
                else:
                    from tools.content.guard import guard_volume
                    guard_volume(self.identity)
        finally:
            if self.transfer is not None:self.transfer._release(self)

    def exchange(self, cdb, size, *, payload=None):
        if self.transfer is not None:
            self.transfer._bind(self.identity,self.diagnostic_only)
            if self.transfer._owner is not self:raise ValueError('Native transfer does not hold this volume handle')
        inquiry = (isinstance(cdb, bytes) and len(cdb) == 6 and cdb[0] == 0x12 and
                   cdb[1] in (0, 1) and cdb[2] in (0, 0x80) and not cdb[3] and
                   cdb[4] == size and not cdb[5] and size in (20, 36) and payload is None)
        frame = bytes((1,)) + b'LNN4' + (256).to_bytes(4, 'big') + bytes(6)
        budget = cdb == b'\xc0' + frame and size == 256 and payload is None
        timing = (cdb in (b'\xc5\x01LNN4'+(96).to_bytes(4,'big')+bytes(6),
                          b'\xc7\x01LNN4'+(96).to_bytes(4,'big')+bytes(6)) and
                  size == 96 and payload is None)
        mailbox = (cdb == b'\xc2\x01LNN4' + (4096).to_bytes(4, 'big') + bytes(6) and
                   size == 4096 and payload is None and self.diagnostic_only and self.acquired)
        begin = (cdb == b'\xc1' + frame and size == 256 and isinstance(payload, bytes) and
                 len(payload) == 256 and self.acquired and not self.diagnostic_only)
        fault_page = (isinstance(cdb,bytes) and len(cdb)==16 and cdb[:10]==b'\xc3\x01LNN4'+(4096).to_bytes(4,'big') and
                      cdb[10]<5 and cdb[11:]==bytes(5) and size==4096 and payload is None and self.diagnostic_only and self.acquired)
        fault_restart = (cdb==b'\xc4\x01LNN4'+(256).to_bytes(4,'big')+bytes(6) and size==256 and
                         self.diagnostic_only and self.acquired and isinstance(payload,bytes) and len(payload)==256 and
                         payload==self._reclaim_restart_token and not self._reclaim_restart_sent)
        if begin and self.transfer is not None and payload[136:168].hex()!=self.transfer._pending:
            raise ValueError('Native transfer has no such pending maintenance request')
        # Firmware upload owns this same locked and dismounted normal handle.
        # It never shares a TransferSession with open filesystem writers.
        bulk_owner = (self.acquired and self.dismounted and not self.diagnostic_only and self.transfer is None)
        bulk_status = (bulk_owner and cdb == b'\xca'+frame and size == 256 and payload is None)
        bulk_begin = (bulk_owner and cdb == b'\xc8'+frame and size == 256 and isinstance(payload,bytes) and len(payload)==256)
        bulk_chunk = (bulk_owner and isinstance(cdb,bytes) and len(cdb)==16 and cdb[:10]==b'\xc9\x01LNN4'+(65536).to_bytes(4,'big') and
                      cdb[14:]==bytes(2) and size==65536 and isinstance(payload,bytes) and len(payload)==65536 and
                      int.from_bytes(cdb[10:14],'big')==zlib.crc32(payload))
        group_status = (self.transfer is not None and cdb == b'\xce' + frame and
                        size == 256 and payload is None)
        group_packet = False
        if (self.transfer is not None and getattr(self, '_file_group', None) and
                isinstance(payload, bytes) and len(payload) == size and
                getattr(self, '_group_packet', None) == (cdb, payload)):
            group_packet = ((size == 256 and (cdb, payload[:8]) in
                             ((b'\xcb' + frame, b'LNN4GBG1'), (b'\xcd' + frame, b'LNN4GCM1'))) or
                            (33 <= size <= 65536 and payload[:8] == b'LNN4GCH1' and
                             cdb == b'\xcc\x01LNN4' + size.to_bytes(4, 'big') +
                             zlib.crc32(payload).to_bytes(4, 'big') + bytes(2)))
        extent_read = False
        if (self.transfer is not None and not self.diagnostic_only and not self.dismounted and
                self.identity['sector_bytes'] == 4096 and payload is None and size == 4096 and
                isinstance(cdb, bytes) and len(cdb) == 10 and cdb[:2] == b'\x28\x00' and
                cdb[6:] == b'\x00\x00\x01\x00'):
            byte = int.from_bytes(cdb[2:6], 'big') * 4096
            start = self.identity['partition_offset']
            extent_read = start <= byte and byte + size <= start + self.identity['partition_bytes']
        if self.handle is None or not (extent_read or group_status or group_packet or inquiry or budget or timing or begin or mailbox or fault_page or fault_restart or bulk_status or bulk_begin or bulk_chunk):
            raise ValueError('Select a bounded native query or locked maintenance request')
        if fault_restart:self._reclaim_restart_sent=True
        class Header(ctypes.Structure):
            _fields_ = [('Length', ctypes.c_uint16), ('ScsiStatus', ctypes.c_uint8),
                        ('PathId', ctypes.c_uint8), ('TargetId', ctypes.c_uint8),
                        ('Lun', ctypes.c_uint8), ('CdbLength', ctypes.c_uint8),
                        ('SenseInfoLength', ctypes.c_uint8), ('DataIn', ctypes.c_uint8),
                        ('DataTransferLength', ctypes.c_uint32), ('TimeOutValue', ctypes.c_uint32),
                        ('DataBufferOffset', ctypes.c_size_t), ('SenseInfoOffset', ctypes.c_uint32),
                        ('Cdb', ctypes.c_uint8 * 16)]
        class Packet(ctypes.Structure):
            _fields_ = [('header', Header), ('sense', ctypes.c_uint8 * 32), ('data', ctypes.c_uint8 * size)]
        assert ctypes.sizeof(Header) == (56 if ctypes.sizeof(ctypes.c_void_p) == 8 else 44)
        packet = Packet(); header = packet.header
        header.Length = ctypes.sizeof(Header); header.CdbLength = len(cdb)
        header.SenseInfoLength = 32; header.DataIn = int(payload is None)
        header.DataTransferLength = size; header.TimeOutValue = 10
        header.DataBufferOffset = Packet.data.offset; header.SenseInfoOffset = Packet.sense.offset
        header.Cdb[:len(cdb)] = cdb
        if payload is not None: packet.data[:] = payload
        returned = ctypes.c_uint32()
        if not self.kernel.DeviceIoControl(self.handle, 0x4d004, ctypes.byref(packet), ctypes.sizeof(packet),
                                           ctypes.byref(packet), ctypes.sizeof(packet), ctypes.byref(returned), None):
            raise ctypes.WinError(ctypes.get_last_error())
        if (header.ScsiStatus or header.DataTransferLength != size or
                returned.value < (Packet.data.offset + size if payload is None else ctypes.sizeof(Header))):
            raise RuntimeError('Native Nano SCSI operation failed: status=' + str(header.ScsiStatus) +
                               ', bytes=' + str(header.DataTransferLength) + ', sense=' + bytes(packet.sense).hex())
        return bytes(packet.data[:size])

    def media_state(self):
        from tools.link.nano4_media import decode
        from tools.studio.nano4_native_media import _saved
        # Admission was verified before locking. Re-reading Nano files while
        # locked would fail; only immutable host handoff data is used here.
        proof = self.proof
        if not proof:
            raise ValueError('Native media handoff is missing')
        handoff = _saved(proof['receipt'])
        result=decode(self.exchange(bytes((0xc0, 1)) + b'LNN4' + (256).to_bytes(4, 'big') + bytes(6), 256),
                      expected_build=handoff['identity']['build_id'],
                      expected_installation=proof['installation_id'],
                      expected_generation=handoff['identity']['generation'])
        if self.transfer is not None:
            try:self.transfer._observe(result)
            except ValueError as error:
                error.observation=dict(result)
                raise
        return result

    def storage_timing(self):
        """Read counters on this same owner, bracketed by exact native identity.

        These uint32 counters wrap and some intervals are nested. They are
        observations, never a write budget or evidence that a flush finished.
        """
        from tools.link.nano4_storage_timing import transport, write_detail
        before = self.media_state()
        suffix = b'\x01LNN4'+(96).to_bytes(4,'big')+bytes(6)
        totals = transport(self.exchange(b'\xc5'+suffix, 96))
        detail = write_detail(self.exchange(b'\xc7'+suffix, 96))
        after = self.media_state()
        fields = ('build_id', 'installation_id', 'running_generation', 'boot_generation',
                  'source_epoch', 'root_generation', 'root_sha256')
        if any(before[k] != after[k] for k in fields):
            raise ValueError('Nano storage changed while sampling timing counters')
        return dict(format='linnet-n58-storage-timing-v1', cumulative=True,
                    counters_wrap_uint32=True, detail_intervals_may_overlap=True,
                    native={k:after[k] for k in fields}, transport=totals, write_detail=detail)


class TransferSession:
    """Retain one verified handoff; every window still observes the live owner."""
    def __init__(self,identity):
        self.identity=dict(identity)
        self._active=False;self._used=False;self._owner=None
        self._proof=None;self._binding=None;self._last=None;self._pending=None

    def __enter__(self):
        from tools.studio.nano4_native_media import BINDING
        if self._used:raise ValueError('Native transfer sessions cannot be reused')
        self._used=True
        with VolumeOwner(self.identity,locked=True) as owner:
            initial=owner.media_state()
            self.identity=dict(owner.identity);self._proof=dict(owner.proof)
        if (not initial['ready'] or not initial['budget_valid'] or
                not initial['maintenance_supported'] or initial['unsafe'] or
                initial['error'] or initial['maintenance_result']==1):
            raise ValueError('Native transfer requires its idle admitted owner')
        self._binding=tuple((k,self.identity.get(k)) for k in (*BINDING,'linnet_usb_serial'))
        self._last=dict(initial);self._active=True
        return self

    def _bind(self,identity,diagnostic_only=False):
        if (not self._active or diagnostic_only or
                any(identity.get(k)!=v for k,v in self._binding)):
            raise ValueError('Native transfer is closed or its mounted identity changed')

    def _open(self,owner):
        self._bind(owner.identity)
        if self._owner is not None:raise ValueError('Native transfer already has a volume owner')
        self._owner=owner

    def _release(self,owner):
        if self._owner is not owner:raise ValueError('Native transfer volume owner changed')
        self._owner=None

    def _request(self,nonce):
        if (not self._active or self._pending is not None or
                not self._last['ready'] or not self._last['budget_valid'] or
                nonce in (self._last['maintenance_nonce'],'0'*64,'f'*64)):
            raise ValueError('Native transfer cannot start another maintenance request')
        self._pending=nonce

    def _observe(self,value):
        self._bind(self.identity)
        old=self._last
        if (any(value[k]!=old[k] for k in ('build_id','installation_id','running_generation')) or
                value['unsafe'] or value['error'] or value['source_epoch']<old['source_epoch'] or
                value['maintenance_nonce'] not in (old['maintenance_nonce'],self._pending)):
            raise ValueError('Native transfer owner changed or stopped')
        if value['root_generation']:
            if (value['boot_generation']!=old['boot_generation'] or
                    value['root_generation']<old['root_generation'] or
                    value['root_generation']==old['root_generation'] and
                    value['root_sha256']!=old['root_sha256']):
                raise ValueError('Native transfer Root regressed or changed boot')
        elif self._pending is None:
            raise ValueError('Native transfer lost its selected Root')
        if self._pending is None and (not value['ready'] or not value['budget_valid']):
            raise ValueError('Native transfer owner is unexpectedly busy')
        selected={k:old[k] for k in ('root_generation','root_sha256','boot_generation')}
        self._last=dict(value)
        if not value['root_generation']:self._last.update(selected)
        if (value['maintenance_nonce']==self._pending and
                value['maintenance_result']==2 and value['ready'] and value['budget_valid']):
            self._pending=None

    def __exit__(self,kind,value,traceback):
        from tools.content.guard import guard_volume
        from tools.studio.nano4_native_media import require
        try:
            if self._owner is not None:raise ValueError('Native transfer still has an open volume owner')
            if kind is None:
                with VolumeOwner(self.identity,locked=True,transfer=self) as owner:
                    owner.media_state()
                if self._pending is not None:raise ValueError('Native transfer has incomplete maintenance')
                guard_volume(self.identity)
                require(self.identity)
                guard_volume(self.identity)
        finally:self._active=False


def _read(identity, cdb, size, *, locked=False):
    with VolumeOwner(identity, locked=locked) as owner:
        return owner.exchange(cdb, size)


def inquiry(identity, *, locked=False):
    """Double-check the native vendor/product and installation-derived serial.

    Send only standard read-only SCSI INQUIRY through the class driver's volume
    handle. No driver replacement, raw write, reboot or vendor request occurs.
    Optional exclusive-volume qualification flushes existing cached data before
    locking; it adds no raw data write or maintenance command. Access failures
    remain explicit; no elevation or alternative device guess.
    """
    basic = _read(identity, bytes((0x12, 0, 0, 0, 36, 0)), 36, locked=locked)
    serial = _read(identity, bytes((0x12, 1, 0x80, 0, 20, 0)), 20)
    expected = identity['disk_serial']
    if (basic[8:16] != b'LINNET  ' or basic[16:32] != b'IPOD NANO       ' or
            serial[1:4] != bytes((0x80, 0, 16)) or serial[4:20].decode('ascii') != expected):
        raise ValueError('SCSI INQUIRY differs from the guarded native Nano identity')
    return dict(passed=True, disk_serial=expected, vendor=basic[8:16].decode().strip(),
                product=basic[16:32].decode().strip(), revision=basic[32:36].decode(),
                transport='Windows storage class SCSI pass-through', persistent_writes=False,
                exclusive_volume_query=locked, cached_data_flushed=locked)


def media_state(identity, *, locked=False):
    """Read the native owner's page-commit budgets, without starting work."""
    with VolumeOwner(identity, locked=locked) as owner:
        return owner.media_state()


def diagnostic_state(identity):
    """Read the exact failed boot's owner state without reopening Nano files."""
    with VolumeOwner(identity, diagnostic_only=True) as owner:
        serial = owner.exchange(bytes((0x12, 1, 0x80, 0, 20, 0)), 20)
        if serial[1:4] != bytes((0x80, 0, 16)) or serial[4:20].decode('ascii') != identity['disk_serial']:
            raise ValueError('Diagnostic SCSI serial differs from the guarded Nano')
        return owner.media_state()



def diagnostic_mailbox(identity):
    """Read one unchanged terminal fault through MSC without reopening Nano files."""
    with VolumeOwner(identity, locked=True, diagnostic_only=True) as owner:
        serial = owner.exchange(bytes((0x12, 1, 0x80, 0, 20, 0)), 20)
        if serial[1:4] != bytes((0x80, 0, 16)) or serial[4:20].decode('ascii') != identity['disk_serial']:
            raise ValueError('Diagnostic SCSI serial differs from the guarded Nano')
        before = owner.media_state()
        if (before['phase'] != 8 or not before['error'] or before['maintenance_result'] != 4 or
                not before['running_generation'] or not before['root_generation'] or
                before != owner.media_state()):
            raise ValueError('Select one stable terminal native maintenance fault')
        cdb = b'\xc2\x01LNN4' + (4096).to_bytes(4, 'big') + bytes(6)
        first = owner.exchange(cdb, 4096)
        second = owner.exchange(cdb, 4096)
        if first != second or owner.media_state() != before:
            raise ValueError('Native fault changed during diagnostic capture')
        return dict(native=before, mailbox=first, independent_reads_match=True,
                    persistent_writes=False, write_authority=False)


def maintain(identity, goal, journal, *, progress=lambda message: None, timeout=7200,
             transfer=None, refill_goal=None, minimum_head_pages=None, close_open_file=None,
             eject_after=False):
    """Run one durable maintenance request while retaining the volume lock.

    A transfer with an already flushed and verified file can first observe
    available credits. If it needs maintenance, close that file and check
    credits again under the exclusive lock before sending a request.

    eject_after is restricted to a full drain with no shared transfer. Dismount
    before BEGIN and retain the same lock through the single eject attempt;
    return only after matching the running software on Link. An uncertain
    acknowledgement is reconciled by observation, never by repeating either
    command. All filesystem work must finish before this call.
    """
    from pathlib import Path
    import secrets
    import time
    from tools.link.nano4_media import begin_request
    from tools.studio.installer import _save
    journal = Path(journal).absolute()
    if (type(goal) is not int or not 0 <= goal <= 2048 or type(eject_after) is not bool or
            eject_after and (goal or transfer is not None or close_open_file is not None) or
            close_open_file is not None and (transfer is None or not goal or not callable(close_open_file)) or
            type(timeout) not in (int, float) or not 0 < timeout <= 7200 or
            refill_goal is not None and (not goal or type(refill_goal) is not int or not goal <= refill_goal <= 2048) or
            minimum_head_pages is not None and (not goal or type(minimum_head_pages) is not int or
                                                not 1 <= minimum_head_pages <= 64) or
            journal.exists() or journal.drive.casefold() == Path(identity['root']).drive.casefold()):
        raise ValueError('Select a new host maintenance journal and bounded timeout')
    state = dict(format='linnet-n58-media-window-transaction-v1', passed=False,
                 phase='preflight', automatic_mutation_replay=False, goal=goal, refill_goal=refill_goal,
                 minimum_head_pages=minimum_head_pages,
                 volume_identity=identity, eject_after=eject_after)
    def record(phase, **values):
        state.update(phase=phase, **values)
        _save(journal, state, durable=True)
    def sufficient(before):
        head_room = 127 - before['snapshot_parts']
        head_needed = min(64, head_room) if minimum_head_pages is None else minimum_head_pages
        if head_needed > head_room:
            raise RuntimeError('Native checkpoint exceeds the admitted HEAD capacity')
        return (goal and before['budget_valid'] and before['data_page_commits'] >= goal and
                before['head_page_commits'] >= head_needed)
    record('preflight')
    try:
        if close_open_file is not None:
            with VolumeOwner(identity, transfer=transfer) as observer:
                observed = observer.media_state()
            if sufficient(observed):
                record('already-sufficient', before=observed, after=observed, passed=True,
                       request_sent=False, exclusive_volume_lock=False)
                return state
            close_open_file()
        retained=VolumeOwner(identity,locked=True) if transfer is None else VolumeOwner(identity,locked=True,transfer=transfer)
        with retained as owner:
            before = owner.media_state()
            if eject_after:
                # Validate the supported goal-zero operation before dismount.
                # Then include any filesystem clean-bit writes in the drain,
                # and keep Windows excluded until the single eject request.
                begin_request(before, 0, secrets.token_bytes(32))
                record('dismount-attempted', before=before, exclusive_volume_lock=True)
                owner.dismount()
                dismounted = owner.media_state()
                if any(dismounted[key]!=before[key] for key in ('build_id','installation_id',
                        'root_generation','root_sha256','boot_generation','running_generation','source_epoch')):
                    raise RuntimeError('Native owner changed while dismounting storage')
                before = dismounted
                record('dismounted', before=before)
            if sufficient(before):
                record('already-sufficient', before=before, after=before, passed=True,
                       request_sent=False, exclusive_volume_lock=True)
                return state
            nonce = secrets.token_bytes(32)
            # Refill only at the DATA low watermark. A HEAD-only rotation must
            # keep the minimum goal so it can use the existing warm handoff.
            request_goal = refill_goal if refill_goal is not None and before['data_page_commits'] < goal else goal
            request = begin_request(before, request_goal, nonce)
            if transfer is not None:transfer._request(nonce.hex())
            # The complete request and nonce are durable before its sole send.
            record('request-attempted', before=before, nonce=nonce.hex(), request_goal=request_goal,
                   request_hex=request.hex(), request_sent=True, exclusive_volume_lock=True)
            cdb = bytes((0xc1, 1)) + b'LNN4' + (256).to_bytes(4, 'big') + bytes(6)
            try:
                owner.exchange(cdb, 256, payload=request)
                record('request-acknowledged')
            except (OSError, RuntimeError) as error:
                record('request-acknowledgement-uncertain', error=str(error),
                       winerror=getattr(error, 'winerror', None))
            deadline = time.monotonic() + timeout
            acknowledgement_deadline = min(deadline, time.monotonic() + 60)
            last = None
            started = time.monotonic()
            sampled = reported = started-5
            reported_phase = None
            status_failures = 0
            while time.monotonic() < deadline:
                try:
                    after = owner.media_state()
                    status_failures = 0
                except OSError as error:
                    # Windows can reset BOT after a status transport error
                    # while the already accepted maintenance keeps running.
                    # Re-read C0 only, using this same locked handle and nonce.
                    # Never repeat BEGIN or turn a failed query into success.
                    if getattr(error, 'winerror', None) != 31:
                        raise
                    status_failures += 1
                    state.setdefault('status_transport_errors', []).append(
                        dict(winerror=31, detail=str(error), consecutive=status_failures))
                    record('read-only-status-unavailable', consecutive_status_failures=status_failures)
                    if status_failures >= 3:
                        raise
                    time.sleep(.25 * status_failures)
                    continue
                if (after['boot_generation'] not in (0, before['boot_generation']) or
                        after['source_epoch'] < before['source_epoch'] or
                        after['root_generation'] and after['root_generation'] < before['root_generation'] or
                        after['root_generation'] == before['root_generation'] and
                        after['root_sha256'] != before['root_sha256']):
                    raise RuntimeError('Native maintenance owner identity regressed or changed boot')
                key = (after['phase'], after['source_epoch'], after['maintenance_result'],
                       after['maintenance_nonce'], after['flags'], after.get('error'))
                now = time.monotonic()
                if key != last or now-sampled>=5:
                    record('observing-maintenance', after=after, elapsed_seconds=round(now-started,3))
                    last = key
                    sampled = now
                if after['phase']!=reported_phase or now-reported>=5:
                    seconds = int(now-started)
                    elapsed = f'{seconds//60} min {seconds%60:02d} sec' if seconds>=60 else f'{seconds} sec'
                    step = {1:'Checking Nano storage',4:'Checking Nano storage',36:'Saving Nano storage',
                            38:'Reclaiming Nano storage',39:'Reclaiming Nano storage'}.get(after['phase'],
                                                                                      'Finishing Nano storage changes')
                    progress(f'{step}… {elapsed} elapsed. Keep USB connected.')
                    reported = now
                    reported_phase = after['phase']
                if after['maintenance_nonce'] != nonce.hex():
                    if after['maintenance_nonce'] != before['maintenance_nonce']:
                        raise RuntimeError('Another maintenance request owns the Nano')
                    if time.monotonic() >= acknowledgement_deadline:
                        raise RuntimeError('Maintenance acceptance remains uncertain; request was not replayed')
                elif after['maintenance_result'] in (3, 4):
                    raise RuntimeError('Nano storage could not finish safely (device error ' +
                                       str(after['error']) + ', result ' + str(after['maintenance_result']) +
                                       '). The request has not been repeated.')
                elif after['maintenance_result'] == 2:
                    if (not after['budget_valid'] or after['data_page_commits'] < request_goal or
                            after['head_page_commits'] < min(64, 127-after['snapshot_parts']) or
                            not goal and (not after.get('full_drain_supported') or after['committed_pages'] or
                                after['head_page_commits']!=127-after['snapshot_parts'])):
                        raise RuntimeError('Nano maintenance completion lacks the requested verified budget')
                    record('verified-maintenance-complete', after=after, passed=not eject_after,
                           full_drain_verified=not goal)
                    if not eject_after:
                        return state
                    record('eject-attempted', eject_attempted=True)
                    try:
                        owner.eject()
                        record('eject-acknowledged')
                    except OSError as error:
                        record('eject-acknowledgement-uncertain',
                               eject_error=dict(detail=str(error), winerror=getattr(error,'winerror',None)))
                    break
                time.sleep(.25)
            else:
                raise TimeoutError('Nano maintenance remains incomplete; inspect this transaction before proceeding')
        # The class handle is closed. Only Link discovery is allowed here;
        # opening the old drive path could remount it after an uncertain eject.
        from tools.studio.media_link import discover
        deadline = time.monotonic()+60
        while time.monotonic()<deadline:
            matches=[row for row in discover() if row.get('native_storage') and
                row.get('native_installation_id')==before['installation_id']]
            if len(matches)>1:
                raise RuntimeError('More than one Nano matches the drained installation')
            if matches:
                connection=matches[0];running=connection['identity']
                if (running['build_id']!=before['build_id'] or
                        running['generation']!=before['running_generation'] or not running['healthy']):
                    raise RuntimeError('Nano software changed during the drain and eject handoff')
                record('drained-and-ejected', passed=True, link_connection=connection,
                       link_reconnected=True)
                return state
            time.sleep(.25)
        detail = state.get('eject_error',{}).get('detail')
        raise TimeoutError('Drained Nano eject has no matched Link connection; inspect without repeating maintenance'+
                           (': '+detail if detail else ''))
    except BaseException as error:
        record('inspection-required', passed=False, error_type=type(error).__name__,
               error=str(error), winerror=getattr(error, 'winerror', None),
               failed_observation=getattr(error, 'observation', None))
        diagnostics = _capture_terminal_diagnostics(identity, journal, state, error)
        if diagnostics is not None:
            try:
                record('inspection-required', diagnostics=diagnostics)
            except Exception as persistence_error:
                error.add_note('Diagnostic metadata could not be saved: ' + str(persistence_error))
        raise


def _capture_terminal_diagnostics(identity, journal, state, error):
    """Preserve one exact failed request after its class handle has closed."""
    from pathlib import Path
    import hashlib
    observed = getattr(error, 'observation', None) or state.get('after')
    before = state.get('before')
    if (not isinstance(error, Exception) or not isinstance(observed, dict) or
            not isinstance(before, dict) or not state.get('request_sent') or
            observed.get('phase') != 8 or not observed.get('error') or
            observed.get('maintenance_result') != 4 or
            observed.get('maintenance_nonce') != state.get('nonce') or
            any(observed.get(key) != before.get(key) for key in
                ('build_id', 'installation_id', 'running_generation', 'boot_generation')) or
            not observed.get('root_generation') or
            observed['root_generation'] < before.get('root_generation', 0) or
            observed['root_generation'] == before.get('root_generation') and
                observed.get('root_sha256') != before.get('root_sha256') or
            observed.get('source_epoch', 0) < before.get('source_epoch', 0)):
        return None
    try:
        capture = diagnostic_mailbox(identity)
        if capture['native'] != observed:
            raise ValueError('The failed maintenance observation changed before capture')
        mailbox = capture.pop('mailbox')
        if len(mailbox) != 4096:
            raise ValueError('The retained diagnostic mailbox has an invalid length')
        path = Path(journal).with_name(Path(journal).stem + '-mailbox.bin')
        with path.open('xb', buffering=0) as output:
            if output.write(mailbox) != len(mailbox):
                raise OSError('Diagnostic host sidecar write was short')
            os.fsync(output.fileno())
        capture.update(path=str(path), sha256=hashlib.sha256(mailbox).hexdigest(),
                       bytes=len(mailbox), request_replayed=False)
        from tools.link import nano4_native_os
        for name, decoder in (('maintenance', 'decode_media_fault'), ('merge', 'decode_merge_fault'),
                              ('background', 'decode_background_reclaim_fault')):
            try:
                capture[name] = getattr(nano4_native_os, decoder)(mailbox,
                    expected_build=observed['build_id'],
                    expected_generation=observed['running_generation'])
            except (ValueError, AttributeError) as invalid:
                capture[name] = dict(invalid=str(invalid))
        if mailbox[0xa40:0xa4c] == b'LNN4SIO1\x05\x00\x00\x00':
            try:
                capture['base_program'] = nano4_native_os.decode_storage_fault(mailbox,
                    expected_build=observed['build_id'], expected_generation=observed['running_generation'])
            except ValueError as invalid:
                capture['base_program'] = dict(invalid=str(invalid))
        if observed.get('error') == 48 and observed.get('reclaim_fault_supported'):
            # The original owner has closed. Preserve two complete independent
            # fixed captures before a single identity-bound restart request.
            # Keep the original operation failed; neither C1 nor its copy is retried.
            from tools.studio.nano4_reclaim_fault import capture as capture_fault
            destination = path.with_name(path.stem + '-prefix')
            try:
                capture['prefix'] = capture_fault(identity, destination, restart=True)
            except Exception as prefix_error:
                capture['prefix'] = dict(capture_failed=True, error_type=type(prefix_error).__name__,
                                         detail=str(prefix_error), request_replayed=False)
        return capture
    except Exception as capture_error:
        return dict(capture_failed=True, error_type=type(capture_error).__name__,
                    detail=str(capture_error), request_replayed=False)
