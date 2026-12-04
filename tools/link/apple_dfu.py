"""Apple Windows DFU transport, using the installed Apple driver (no replacement).

Supports Apple's legacy PIPE0 and newer Apple WinUSB interfaces without
replacing the installed driver. All transfers use bounded overlapped I/O.
"""
import ctypes as c
from ctypes import wintypes as w
import os
import re
import struct
import time
import uuid
import queue
import threading
import hashlib


# A driver may block in ReadFile itself even on an overlapped handle. Keep
# native calls on one retained worker per connection. A timed-out worker owns
# its buffers/OVERLAPPED/event until actual retirement; no thread is killed.
_retiring = {}
_retiring_lock = threading.Lock()


def _connection_key(path):
    return path.casefold().split('#{', 1)[0]


class _Request:
    def __init__(self, args, setup_words=None, deadline=None, monitor_words=False):
        self.args = args
        self.setup_words = setup_words
        self.monitor_words = monitor_words
        self.deadline = deadline
        self.done = threading.Event()
        self.cancel_done = threading.Event()
        self.cancel_done.set()
        self.cancelled = False
        self.result = None
        self.error = None


class GUID(c.Structure):
    _fields_ = [('data', c.c_ubyte * 16)]


class Interface(c.Structure):
    _fields_ = [('size', w.DWORD), ('guid', GUID), ('flags', w.DWORD), ('reserved', c.c_size_t)]


class Overlapped(c.Structure):
    _fields_ = [('internal', c.c_size_t), ('internal_high', c.c_size_t),
                ('offset', w.DWORD), ('offset_high', w.DWORD), ('event', w.HANDLE)]


class SetupPacket(c.Structure):
    _pack_ = 1
    _fields_ = [('request_type', c.c_ubyte), ('request', c.c_ubyte),
                ('value', w.WORD), ('index', w.WORD), ('length', w.WORD)]


def interfaces(*, pids=(0x1223, 0x1250)):
    if not pids or any(type(pid) is not int or not 1 <= pid <= 0xffff for pid in pids):
        raise ValueError('Expected explicit Apple DFU product IDs')
    if os.name != 'nt':
        raise RuntimeError('Apple DFU transport requires Windows')
    api = c.WinDLL('setupapi', use_last_error=True)
    api.SetupDiGetClassDevsW.argtypes = [c.POINTER(GUID), w.LPCWSTR, w.HWND, w.DWORD]
    api.SetupDiGetClassDevsW.restype = w.HANDLE
    api.SetupDiEnumDeviceInterfaces.argtypes = [w.HANDLE, c.c_void_p, c.POINTER(GUID), w.DWORD, c.POINTER(Interface)]
    api.SetupDiGetDeviceInterfaceDetailW.argtypes = [w.HANDLE, c.POINTER(Interface), c.c_void_p, w.DWORD, c.POINTER(w.DWORD), c.c_void_p]
    api.SetupDiDestroyDeviceInfoList.argtypes = [w.HANDLE]
    # Published by Apple's signed INF. Its filter can expose both interfaces
    # while refusing direct opens of the WinUSB interface (ERROR_NOT_SUPPORTED).
    # Prefer the compatible mux interface when present. Enumerate each USB
    # instance once, retaining direct WinUSB for drivers that expose only it.
    result = {}
    for identifier, transport in (
            ('b8085869-feb9-404b-8cb1-1e5c14fa8c54', 'apple-pipe0'),
            ('664be590-54bd-4964-8a8c-6cd1314f6dc2', 'winusb')):
        guid = GUID((c.c_ubyte * 16).from_buffer_copy(uuid.UUID(identifier).bytes_le))
        for row in _enumerate_interfaces(api, guid, pids):
            key = '#'.join(row['path'].split('#')[:3]).casefold()
            result.setdefault(key, dict(**row, transport=transport))
    return list(result.values())


def _enumerate_interfaces(api, guid, pids):
    handle = api.SetupDiGetClassDevsW(c.byref(guid), None, None, 0x12)
    if handle == c.c_void_p(-1).value:
        raise c.WinError(c.get_last_error())
    result = []
    try:
        for index in range(64):
            item = Interface(); item.size = c.sizeof(item)
            if not api.SetupDiEnumDeviceInterfaces(handle, None, c.byref(guid), index, c.byref(item)):
                if c.get_last_error() == 259:
                    return result
                raise c.WinError(c.get_last_error())
            size = w.DWORD()
            api.SetupDiGetDeviceInterfaceDetailW(handle, c.byref(item), None, 0, c.byref(size), None)
            if not 8 <= size.value <= 65536:
                raise RuntimeError('Invalid DFU interface path length')
            data = c.create_string_buffer(size.value)
            c.cast(data, c.POINTER(w.DWORD))[0] = 8 if c.sizeof(c.c_void_p) == 8 else 6
            if not api.SetupDiGetDeviceInterfaceDetailW(handle, c.byref(item), data, size.value, None, None):
                raise c.WinError(c.get_last_error())
            path = c.wstring_at(c.addressof(data) + 4)
            match = re.search(r'vid_05ac&pid_([0-9a-f]{4})', path, re.I)
            if match and int(match[1], 16) in pids:
                result.append(dict(path=path, vid=0x05ac, pid=int(match[1], 16)))
        raise RuntimeError('DFU interface enumeration exceeded its bound')
    finally:
        api.SetupDiDestroyDeviceInfoList(handle)


class AppleDFU:
    def __init__(self, path, *, pids=(0x1223, 0x1250)):
        self._key = _connection_key(path)
        with _retiring_lock:
            if self._key in _retiring:
                raise RuntimeError('Previous Apple USB I/O is still retiring; reconnect is not yet safe')
            if len(_retiring) >= 8:
                raise RuntimeError('Apple USB recovery is pending; no further connections may be opened')
        selected = [item for item in interfaces(pids=pids) if item['path'] == path]
        if len(selected) != 1:
            raise ValueError('Select a currently enumerated Apple DFU interface')
        self.transport = selected[0]['transport']
        self.winusb = None
        self.interface = w.HANDLE()
        self.api = k = c.WinDLL('kernel32', use_last_error=True)
        k.CreateFileW.argtypes = [w.LPCWSTR,w.DWORD,w.DWORD,c.c_void_p,w.DWORD,w.DWORD,w.HANDLE]
        k.CreateFileW.restype = w.HANDLE
        k.CreateEventW.argtypes = [c.c_void_p,w.BOOL,w.BOOL,w.LPCWSTR]; k.CreateEventW.restype = w.HANDLE
        for name in ('ReadFile', 'WriteFile'):
            getattr(k,name).argtypes = [w.HANDLE,c.c_void_p,w.DWORD,c.POINTER(w.DWORD),c.POINTER(Overlapped)]
        k.GetOverlappedResult.argtypes = [w.HANDLE,c.POINTER(Overlapped),c.POINTER(w.DWORD),w.BOOL]
        k.CancelIoEx.argtypes = [w.HANDLE,c.POINTER(Overlapped)]
        k.WaitForSingleObject.argtypes = [w.HANDLE,w.DWORD]
        k.CloseHandle.argtypes = [w.HANDLE]
        k.CreateSemaphoreW.argtypes = [c.c_void_p,w.LONG,w.LONG,w.LPCWSTR]
        k.CreateSemaphoreW.restype = w.HANDLE
        k.ReleaseSemaphore.argtypes = [w.HANDLE,w.LONG,c.POINTER(w.LONG)]
        self.handle = None
        self._lease = None
        try:
            # Media Manager discovery and a developer upload must not issue
            # concurrent SETUPs, including from separate Windows processes.
            # A semaphore may be released by the actual I/O retirement worker;
            # unlike a mutex, its ownership is not tied to the opening thread.
            name='Local\\Linnet.AppleUSB.'+hashlib.sha256(self._key.encode('utf-8')).hexdigest()
            lease=k.CreateSemaphoreW(None,1,1,name)
            if not lease:raise c.WinError(c.get_last_error())
            acquired=k.WaitForSingleObject(lease,0)
            if acquired!=0:
                error=c.WinError(c.get_last_error()) if acquired==0xffffffff else RuntimeError('Apple USB connection is in use')
                k.CloseHandle(lease)
                raise error
            self._lease=lease
            self._open_native(path)
        except BaseException:
            self._close_native()
            raise
        self.poisoned = False
        self._lock = threading.Lock()
        self._queue = queue.SimpleQueue()
        self._pending = None
        self._closing = False
        self._closed = threading.Event()
        self._thread_handle = None
        self._worker = threading.Thread(target=self._run, name='Apple USB I/O', daemon=True)
        try:
            self._worker.start()
        except BaseException:
            self._close_native()
            raise

    def _open_native(self,path):
        k=self.api
        self.handle = k.CreateFileW(path if self.transport == 'winusb' else path + '\\PIPE0',
                                    0xc0000000, 3, None, 3, 0x40000000, None)
        if self.handle == c.c_void_p(-1).value:
            error=c.WinError(c.get_last_error());self.handle=None
            raise error
        if self.transport == 'winusb':
            # Windows inbox DLL; no libusb, driver installation, or compiler.
            u = c.WinDLL('winusb', use_last_error=True)
            u.WinUsb_Initialize.argtypes = [w.HANDLE, c.POINTER(w.HANDLE)]
            u.WinUsb_Initialize.restype = w.BOOL
            u.WinUsb_Free.argtypes = [w.HANDLE]
            u.WinUsb_Free.restype = w.BOOL
            u.WinUsb_ControlTransfer.argtypes = [w.HANDLE, SetupPacket, c.c_void_p,
                                                 w.ULONG, c.POINTER(w.ULONG), c.POINTER(Overlapped)]
            u.WinUsb_ControlTransfer.restype = w.BOOL
            interface=w.HANDLE()
            if not u.WinUsb_Initialize(self.handle, c.byref(interface)):
                error = c.WinError(c.get_last_error())
                k.CloseHandle(self.handle); self.handle = None
                raise error
            self.interface=interface
            self.winusb = u

    def _close_native(self):
        if self.interface.value:
            self.winusb.WinUsb_Free(self.interface); self.interface = w.HANDLE()
        if self.handle is not None:
            self.api.CloseHandle(self.handle); self.handle = None
        if self._lease is not None:
            self.api.ReleaseSemaphore(self._lease,1,None)
            self.api.CloseHandle(self._lease);self._lease=None

    def _fence(self):
        with _retiring_lock:
            _retiring[self._key] = self

    def _run(self):
        # Pin the native thread object before dispatch; a later cancellation
        # must never address a recycled thread ID. These APIs do not terminate
        # threads. Cancellation is best effort, not completion evidence.
        k = self.api
        k.GetCurrentThreadId.restype = w.DWORD
        k.OpenThread.argtypes = [w.DWORD, w.BOOL, w.DWORD]
        k.OpenThread.restype = w.HANDLE
        k.CancelSynchronousIo.argtypes = [w.HANDLE]
        k.CancelSynchronousIo.restype = w.BOOL
        self._thread_handle = k.OpenThread(1, False, k.GetCurrentThreadId())
        last = None
        try:
            while True:
                request = self._queue.get()
                if request is None:
                    break
                last = request
                try:
                    with self._lock:
                        if request.cancelled or self._closing:
                            raise TimeoutError('Apple USB request expired before dispatch')
                    if request.setup_words is None:
                        request.result = self._control_native(*request.args)
                    else:
                        request.result = self._setup_words_native(request.setup_words,request.deadline,monitor=request.monitor_words)
                except BaseException as error:
                    request.error = error
                finally:
                    with self._lock:
                        self._pending = None
                        if request.error is not None:
                            self.poisoned = True
                        if self.poisoned or self._closing:
                            self._fence()
                        request.done.set()
                        stopping = self.poisoned or self._closing
                if stopping:
                    break
        finally:
            # Cancellation can itself stall in a broken driver. Retain all
            # resources and the connection fence in that case too.
            if last is not None:
                last.cancel_done.wait()
            try:
                self._close_native()
            finally:
                if self._thread_handle:
                    k.CloseHandle(self._thread_handle)
                with _retiring_lock:
                    if _retiring.get(self._key) is self:
                        del _retiring[self._key]
                self._closed.set()

    def _cancel(self, request):
        try:
            # CancelIoEx is process/handle scoped. The synchronous cancellation
            # also covers a driver blocking before returning ERROR_IO_PENDING.
            # Neither result permits release of the worker's native buffers.
            self.api.CancelIoEx(self.handle, None)
            if self._thread_handle:
                self.api.CancelSynchronousIo(self._thread_handle)
        finally:
            request.cancel_done.set()

    def close(self):
        with self._lock:
            if not self._closing and not self._closed.is_set():
                self._closing = True
                self._fence()
                self._queue.put(None)
        # Native handle closure also stays on the worker; UI callers have a
        # bounded wait even if a driver refuses to retire a cancelled request.
        self._closed.wait(.25)

    def __enter__(self): return self
    def __exit__(self, *_): self.close()

    def control(self, request_type, request, value=0, index=0, data=b'', length=None, timeout_ms=3000):
        return self._submit((request_type,request,value,index,data,length,timeout_ms),timeout_ms)

    def write_setup_words(self, data, timeout):
        """One worker job for the existing native Link SETUP-word stream.

        Each USB request remains 1..4 bytes in SETUP, with no OUT payload.
        The caller retains Link's frame/ACK window and uncertainty handling.
        """
        if not isinstance(data,bytes) or not 1<=len(data)<=8192:
            raise ValueError('Expected 1..8192 native Link stream bytes')
        if not isinstance(timeout,(int,float)) or not 0<timeout<=10:
            raise ValueError('Native Link word batch exceeds its time bound')
        timeout_ms=max(1,int(timeout*1000))
        return self._submit(None,timeout_ms,setup_words=data,deadline=time.monotonic()+timeout)

    def write_monitor_words(self, data, timeout):
        """Batch only the existing volatile SRAM0x5a SETUP-word stream."""
        if getattr(self, '_nano_raw_readout_bytes', None) not in (64, 4352):
            raise ValueError('Monitor upload requires a validated monitor handshake')
        if not isinstance(data, bytes) or not 1 <= len(data) <= 4096:
            raise ValueError('Expected1..4096 monitor staging bytes')
        if not isinstance(timeout, (int, float)) or not 0 < timeout <= 10:
            raise ValueError('Monitor word batch exceeds its time bound')
        return self._submit(None, max(1, int(timeout*1000)), setup_words=data,
                            deadline=time.monotonic()+timeout, monitor_words=True)

    def _setup_words_native(self,data,deadline,*,monitor=False):
        for offset in range(0,len(data),4):
            if self._closing or self.poisoned:
                raise TimeoutError('Native Link word batch stopped before the next request')
            remaining=deadline-time.monotonic()
            if remaining<=0:
                raise TimeoutError('Native Link word batch deadline expired')
            chunk=data[offset:offset+4];word=int.from_bytes(chunk,'little')
            self._control_native(0x40,0x5a if monitor else 0xe3+len(chunk),word&0xffff,word>>16,b'',None,
                                 min(10000,max(1,int(remaining*1000))))
        if time.monotonic()>deadline:
            raise TimeoutError('Native Link word batch completed after its deadline')
        return None

    def _submit(self,args,timeout_ms,*,setup_words=None,deadline=None,monitor_words=False):
        with self._lock:
            if self.poisoned or self._closing or self._closed.is_set():
                raise RuntimeError('DFU transport closed or uncertain; reconnect before continuing')
            if self._pending is not None:
                raise RuntimeError('An Apple USB request is already active')
            if type(timeout_ms) is not int or not 1 <= timeout_ms <= 10000:
                raise ValueError('DFU control transfer exceeds its time bound')
            job = _Request(args,setup_words=setup_words,deadline=deadline,monitor_words=monitor_words)
            self._pending = job
            self._queue.put(job)
        if not job.done.wait(timeout_ms / 1000):
            with self._lock:
                if not job.done.is_set():
                    self.poisoned = self._closing = job.cancelled = True
                    self._fence()
                    job.cancel_done.clear()
                    cancellation = threading.Thread(target=self._cancel, args=(job,),
                                                    name='Apple USB cancellation', daemon=True)
                    try:
                        cancellation.start()
                    except RuntimeError:
                        # The retained I/O worker still owns native memory.
                        # Failure to start best-effort cancellation must not
                        # strand the separate cancellation-retirement barrier.
                        job.cancel_done.set()
                    error = TimeoutError('Apple USB request timed out; acceptance is unknown and must not be replayed')
                    error.winerror = 121
                    raise error
        if job.error is not None:
            raise job.error
        return job.result

    @property
    def control_read_limit(self):
        # Apple's PIPE0 driver rejects control payloads above2KB. Native
        # WinUSB can use the verified monitor's complete raw-page window.
        return 4352 if self.transport == 'winusb' else 2048

    def _control_native(self, request_type, request, value, index, data, length, timeout_ms):
        if self.poisoned or self.handle is None:
            raise RuntimeError('DFU transport closed or uncertain; reconnect before continuing')
        incoming = bool(request_type & 0x80)
        size = length if incoming else len(data)
        # Larger IN reads belong only to a hash/challenge-verified Nano
        # monitor. BootROM, other requests and all OUT transfers stay at2KB.
        limit = (self.control_read_limit if request_type == 0xc0 and request == 0x56 and
                 getattr(self, '_nano_raw_readout_bytes', 64) == 4352 else 2048)
        if type(size) is not int or not 0 <= size <= limit or not 1 <= timeout_ms <= 10000:
            raise ValueError('DFU control transfer exceeds its bound')
        packet = struct.pack('<BBHHH', request_type, request, value, index, size)
        winusb = self.transport == 'winusb'
        payload = bytes(size) if incoming else data
        buffer = c.create_string_buffer(payload if winusb else packet + payload,
                                         max(1, size) if winusb else 8+size)
        operation = Overlapped(); operation.event = self.api.CreateEventW(None, True, False, None)
        if not operation.event: raise c.WinError(c.get_last_error())
        count = w.DWORD()
        try:
            if winusb:
                completed = self.winusb.WinUsb_ControlTransfer(self.interface,
                    SetupPacket.from_buffer_copy(packet), buffer, size, c.byref(count), c.byref(operation))
            else:
                method = self.api.ReadFile if incoming else self.api.WriteFile
                completed = method(self.handle, buffer, len(buffer), c.byref(count), c.byref(operation))
            if not completed:
                if c.get_last_error() != 997: raise c.WinError(c.get_last_error())
                if self.api.WaitForSingleObject(operation.event, timeout_ms) != 0:
                    self.api.CancelIoEx(self.handle, c.byref(operation))
                    # Cancellation must retire before the native buffer is released.
                    self.api.GetOverlappedResult(self.handle, c.byref(operation), c.byref(count), True)
                    self.poisoned = True
                    raise TimeoutError('DFU transfer timed out; acceptance is unknown')
                if not self.api.GetOverlappedResult(self.handle, c.byref(operation), c.byref(count), False):
                    raise c.WinError(c.get_last_error())
            expected = size if winusb else 8+size
            if count.value != expected:
                raise OSError(f'Short Apple DFU transfer: {count.value}/{expected}')
            return bytes(buffer[:size] if winusb else buffer[8:]) if incoming else b''
        except OSError:
            self.poisoned = True
            raise
        finally:
            self.api.CloseHandle(operation.event)

    def state(self): return self.control(0xa1,5,length=1)[0]

    def clear(self):
        self.control(0x21,4)
        if self.state() != 2: raise RuntimeError('BootROM did not return to DFU idle')

    def status(self):
        data = self.control(0xa1,3,length=6)
        if data[0]: raise RuntimeError(f'DFU device reported error {data[0]}')
        return data[4], int.from_bytes(data[1:4],'little')

    def wait_state(self, wanted, seconds=5):
        deadline = time.monotonic()+seconds
        while time.monotonic()<deadline:
            state, delay = self.status()
            if state in wanted: return state
            if state not in (3,4,6,7): raise RuntimeError(f'Unexpected DFU state {state}')
            time.sleep(min(max(delay/1000, .001), .1))
        raise TimeoutError('DFU state transition timed out')
