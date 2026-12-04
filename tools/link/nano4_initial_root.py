"""Read-only Windows observation of the native initial Root proposal.

All geometry and ownership evidence originate on the Nano. This reader checks
the exact initial proposal and its three frames; it neither publishes a Root nor
turns the returned host evidence into physical program/erase authority.
"""
import hashlib
import struct
import time
import zlib

from tools.studio.nano4_initial_parameters import encode as encode_parameters
from tools.link.nano4_recovery_installation import inspect as installation_info
from tools.inspect.image import inspect as image_info


def status(wire):
    if not isinstance(wire, bytes) or len(wire) != 64 or wire[:8] != b'LNN4RTP1':
        raise ValueError('Invalid native initial preparation response')
    values = struct.unpack_from('<14I', wire, 8)
    if (values[0] > (28 if values[11]==3 else 21) or values[1] > (27 if values[11]==3 else 24) or values[3] > 4 or values[4] > 127 or
            values[5] > 1024 or values[6] not in (0, 512, 4096) or values[10] > 1 or
            values[11] not in (0, 1, 2, 3) or values[12] not in (0, 4224, 4314) or
            (values[11]<2 and (values[0]>16 or values[1]>19)) or
            not 4096 <= values[13] <= 0x100000 or
            bool(values[10]) != (values[0] == 9)):
        raise ValueError('Invalid native initial preparation state')
    return dict(zip(('phase', 'error', 'epoch', 'bank', 'page', 'independent_reads',
        'usb_logical_bytes', 'media_first_page', 'media_pages', 'recovery_read_bytes',
        'ready', 'reserved', 'physical_bytes', 'workspace_bytes'), values))


def _sha(data):
    return hashlib.sha256(data).digest()


def storage_snapshot(device):
    """Read existing storage diagnostics through the preparation owner's handle."""
    raw=device.control(0xc0,0xab,length=64)
    if len(raw)!=64:raise ValueError('Incomplete Nano storage diagnostics')
    values=struct.unpack('<16I',raw)
    if values[0]!=0x524f5453:raise ValueError('Unexpected Nano storage diagnostics')
    names=('magic','phase','error','found','prepared','sectors_low','sectors_high',
           'ready','quarantined','pending','completed','submitted','retries','failed','canceled','coalesced')
    return dict(zip(names,values))


def storage_audit_snapshot(device):
    """Cached native reader/mapper counters; these requests perform no NAND I/O."""
    reader=device.control(0xc0,0xa6,length=64)
    volume=device.control(0xc0,0xa7,length=64)
    if len(reader)!=64 or len(volume)!=64 or volume[:8]!=b'LNN4VOL1':
        raise ValueError('Incomplete native storage audit diagnostics')
    r=struct.unpack_from('<14I',reader,8)
    v=struct.unpack_from('<14I',volume,8)
    if r[7]>4 or v[0]>15:
        raise ValueError('Invalid native storage audit phase')
    result=dict(reader=dict(zip(('initialized','initializing','busy','failed','sectors',
        'sectors_read','errors','phase','error','volume_phase','schedule0','schedule1','schedule2','schedule3'),r)),
        mapper=dict(zip(('phase','error','banks','usable','superblock_pages','endpoint','logs',
        'log_index','log_page','hardware_status','corrected_bits','cache_page','cache_sequence','position'),v)))
    if v[0]==12:
        result['factory']=[]
        names=('phase','error','epoch','source_seal','floor','ordinal','block','page','reads',
               'skipped','records','baseline_row','baseline_seen','historical_excluded')
        for ce in range(4):
            raw=device.control(0xc0,0xb5,index=4+ce,length=64)
            if len(raw)!=64 or raw[:8]!=b'LNN4BBA1':raise ValueError('Incomplete factory storage audit diagnostics')
            f=struct.unpack_from('<14I',raw,8)
            if f[0]>3 or f[1]>7 or f[4]>8192 or f[6]>=8192 or f[7]>128 or f[12]>1:
                raise ValueError('Invalid factory storage audit diagnostics')
            result['factory'].append(dict(zip(names,f)))
    return result


def _u32(data, at):
    return struct.unpack_from('<I', data, at)[0]


def validate(root, frames, evidence, physical_hashes, state, binding, os_image):
    """Reconstruct every byte of the sole initial CLOSED/unconfirmed proposal.

    Chip identifiers here are observations, never a serial or installation key.
    Native code independently authenticates the controller and NAND profile.
    """
    if (not isinstance(root, bytes) or len(root) != 4096 or not isinstance(frames, tuple) or
            len(frames) != 3 or any(not isinstance(f, bytes) or len(f) != 1536 for f in frames) or
            not isinstance(evidence, bytes) or len(evidence) != 1024 or
            not isinstance(physical_hashes, bytes) or len(physical_hashes) != 128 or
            not isinstance(state, dict) or state.get('phase') != 9 or state.get('error') or
            state.get('ready') != 1 or state.get('independent_reads') != 1024 or
            state.get('bank') != 4 or state.get('page') != 0):
        raise ValueError('Incomplete native initial proposal observation')
    wire = encode_parameters(binding)
    installation = installation_info(bytes.fromhex(binding['installation']))
    info = image_info(os_image)
    if (binding['initial_os'] != dict(bytes=len(os_image), sha256=_sha(os_image).hex()) or
            info['target_id'] != 'nano4g-n58s' or info['profile'] != 'release' or
            info['load_address'] != 0x08000000 or info['entry_address'] != 0x08000000):
        raise ValueError('Initial OS differs from the exact preparation binding')
    if (evidence[:8] != b'LNN4ADM1' or struct.unpack_from('<2I', evidence, 8) != (1, 1024) or
            _u32(evidence, 16) != state['epoch'] or not _u32(evidence, 20) or
            _u32(evidence, 24) != 4 or _u32(evidence, 28) not in (4096, 8192) or
            _u32(evidence, 32) != state['physical_bytes'] or
            not 23 < _u32(evidence, 36) <= _u32(evidence, 28) or
            _u32(evidence, 40) != 512 or
            _u32(evidence, 44) != (_u32(evidence, 36)-23)*512 or
            not 0 < _u32(evidence, 48) < 0xffffffff or not _u32(evidence, 56) or
            not 1 <= _u32(evidence, 60) <= 20 or
            _u32(evidence, 1020) != zlib.crc32(evidence[:1020])):
        raise ValueError('Invalid native initial geometry or source evidence')
    first, count = state['media_first_page'], state['media_pages']
    if (type(first) is not int or type(count) is not int or not 0 < first < _u32(evidence, 44) or
            not 0 < count <= _u32(evidence, 44)-first or state['usb_logical_bytes'] not in (512, 4096)):
        raise ValueError('Invalid native initial media extent')
    controls = struct.unpack_from('<3H', evidence, 64)
    if len(set(controls)) != 3 or any(not 0 < c < _u32(evidence, 36) for c in controls):
        raise ValueError('Invalid native initial legacy controls')
    parity = evidence[72:76]
    ids = root[88:136]
    if (any(p not in (13, 26) or 10+8*(512+p) > state['physical_bytes'] for p in parity) or
            ids[:12] in (bytes(12), b'\xff'*12) or any(ids[n:n+12] != ids[:12] for n in (12, 24, 36)) or
            any(evidence[n:n+32] in (bytes(32), b'\xff'*32) for n in
                (80,112,144,176,208,240,272,304,336,368,400)) or
            any(physical_hashes[n:n+32] in (bytes(32), b'\xff'*32) for n in (0,32,64,96))):
        raise ValueError('Incomplete native initial NAND identities')
    expected = bytearray(b'\xff'*4096)
    expected[:8] = b'LNN4JRT4'
    words = (4,1024,1,0,0,4,_u32(evidence,28),state['physical_bytes'],_u32(evidence,36),
        first,count,_u32(evidence,48),_u32(evidence,56),0,1,1,2)
    struct.pack_into('<17I', expected, 8, *words)
    expected[76:82] = evidence[64:70]
    expected[84:88] = parity;expected[88:136] = ids
    boot = bytearray(32)
    struct.pack_into('<4I', boot, 0, 0x544f4f42, 0, 1, 0)
    boot[16] = 255
    struct.pack_into('<I', boot, 28, zlib.crc32(boot[:28]))
    expected[136:168] = boot
    struct.pack_into('<2I', expected, 168, len(os_image), 0)
    expected[176:240] = bytes.fromhex(info['build_id'])+bytes(32)
    expected[240:304] = _sha(os_image)+bytes(32)
    expected[304:336] = bytes.fromhex(installation['apple_sha256'])
    expected[336:368] = bytes.fromhex(binding['desired_sha256'])
    expected[368:432] = bytes(64)
    expected[432:464] = evidence[80:112]
    expected[464:592] = evidence[176:304]
    expected[592:720] = evidence[304:432]
    struct.pack_into('<9I', expected, 720, 0,0,3,binding['apple_bytes'],binding['desired_bytes'],1,0,0xffffffff,0)
    seed = _sha(wire[104:360]+wire[72:104]+expected[432:464]+expected[464:720]+
        struct.pack('<3I',first,count,state['usb_logical_bytes']))
    operation = _sha(seed+_sha(os_image)+struct.pack('<I',len(os_image)))
    expected[756:788] = operation
    expected[788:820] = bytes.fromhex(installation['installation_id'])
    expected[852:884] = operation
    struct.pack_into('<5I', expected, 884, 0,0,0,1,1)
    expected[904:936] = bytes(32)
    struct.pack_into('<I', expected, 936, installation['recovery_bytes'])
    expected[940:972] = bytes.fromhex(installation['recovery_build'])
    expected[972:1004] = bytes.fromhex(installation['recovery_sha256'])
    struct.pack_into('<3I', expected, 1004, 0x314e574f,1,state['usb_logical_bytes'])
    expected[820:852] = _sha(b'LNN4SEM4'+expected[20:28]+expected[32:368]+expected[400:720]+
        expected[724:740]+expected[788:820]+expected[852:1004]+expected[1004:1016])
    struct.pack_into('<I', expected, 1020, zlib.crc32(expected[:1020]))
    if root != expected:
        raise ValueError('Native initial Root differs from the complete expected proposal')
    digest = _sha(root)
    for member, frame in enumerate(frames):
        wanted = bytearray(b'\xff'*1536)
        wanted[:8] = b'LNN4JPG4'
        struct.pack_into('<4IQ', wanted, 8, 4,1536,member,1024,1)
        wanted[32:64] = digest;wanted[64:1088] = root[:1024]
        struct.pack_into('<I', wanted, 1532, zlib.crc32(wanted[:1532]))
        if frame != wanted:
            raise ValueError('Native initial Root frame differs from its exact member and payload')
    return dict(root_sha256=digest.hex(), epoch=state['epoch'],
        installation_id=installation['installation_id'], initial_candidate_slot=0,
        boot_generation=1, startup_confirmed=False, physical_program_authority=False)


def read_ready(device, binding, os_image):
    """Read every byte twice, within one unchanged native preparation epoch."""
    before = status(device.control(0xc0, 0xc3, length=64))
    if before['phase'] != 9 or before['error']:
        raise ValueError('Native initial proposal is not ready')
    def read(selector, size):
        chunks = [device.control(0xc0, 0xc4, value=at, index=selector, length=min(64,size-at))
            for at in range(0,size,64)]
        if any(not isinstance(chunk,bytes) or len(chunk)!=min(64,size-at)
               for at,chunk in zip(range(0,size,64),chunks)):
            raise ValueError('Short native initial proposal readback')
        return b''.join(chunks)
    def capture():
        common=(read(0,4096),tuple(read(n,1536) for n in (1,2,3)),read(4,1024),read(5,128),
                read(6,256) if before['reserved']>=1 else None)
        if before['reserved']<2:return (*common,None,None,None,None,None)
        provisional=read(7,352)
        size=_u32(provisional,24)
        if not 144<=size<=12420 or (size-132)%12:
            raise ValueError('Invalid provisional recovery table size')
        current=(*common,provisional,read(8,size))
        if before['reserved']<3:return (*current,None,None,None)
        return (*current,read(9,1536),read(10,4160),read(11,512))
    first = capture();second = capture()
    after = status(device.control(0xc0, 0xc3, length=64))
    if first != second or before != after:
        raise ValueError('Native initial proposal changed during independent readback')
    proof = validate(*first[:4], before, binding, os_image)
    result=dict(proof=proof, state=before, root=first[0], frames=first[1],
        evidence=first[2], physical_hashes=first[3])
    if first[4] is not None:
        from tools.studio.nano4_initial_quarantine import observation
        # This report is evidence only; the control-layout gate still applies.
        result['quarantine_observation']=observation(first[4],first[0],first[2],os_image)
        result['quarantine_observation_wire']=first[4]
    if first[5] is not None:
        from tools.studio.nano4_initial_recovery import placement
        result['provisional_recovery']=placement(first[5],first[6],first[0],first[2],first[3],os_image)
        result['provisional_recovery_wire']=first[5]
        result['provisional_recovery_map']=first[6]
    if first[7] is not None:
        from tools.studio.nano4_initial_relocation import validate as relocation_plan
        hello=device.control(0xc0,0xa0,length=64)
        if len(hello)!=64 or hello[:8]!=b'LNN4OS01':
            raise ValueError('Native relocation-plan initializer identity is unavailable')
        result['initial_relocation']=relocation_plan(first[7],first[8],first[9],root=first[0],
            evidence=first[2],physical_hashes=first[3],placement=first[5],map_data=first[6],
            binding=binding,os_image=os_image,preparation_build=hello[8:40].hex())
        result['initial_relocation_frame']=first[7]
        result['initial_relocation_successor']=first[8]
        result['initial_relocation_files']=first[9]
    return result


def begin(device, usb_logical_bytes):
    if type(usb_logical_bytes) is not int or usb_logical_bytes not in (512,4096):
        raise ValueError('Use the independently discovered Windows logical block size')
    current = status(device.control(0xc0, 0xc3, length=64))
    if current['phase'] or current['error']:
        raise ValueError('Initial preparation already started; inspect it without replay')
    device.control(0x40,0xc3,value=usb_logical_bytes,index=0x4c4e)


def wait_ready(device, binding, os_image, *, timeout_seconds=1200, progress=lambda message: None):
    if type(timeout_seconds) is not int or not 1<=timeout_seconds<=3600:
        raise ValueError('Bound the native initial preparation wait')
    deadline = time.monotonic()+timeout_seconds
    while time.monotonic()<deadline:
        current = status(device.control(0xc0,0xc3,length=64))
        if current['error'] or current['phase']==11:
            # Preserve the terminal native state in the owner's normal status
            # journal, rather than leaving the last in-progress checkpoint.
            progress(current)
            raise RuntimeError('Native initial preparation refused: '+str(current['error']))
        if current['phase']==9:
            return read_ready(device,binding,os_image)
        progress(current)
        time.sleep(.1)
    raise TimeoutError('Native initial preparation did not finish; inspect without repeating admission')


def publication_status(wire):
    """Decode the native publisher; this is never a substitute for Root selection."""
    if not isinstance(wire, bytes) or len(wire)!=64 or wire[:8]!=b'LNN4RPU1':
        raise ValueError('Invalid native initial publication response')
    v=struct.unpack_from('<14I',wire,8)
    if (v[0]>5 or v[1]>6 or v[3]>3 or v[5]>7 or v[6]>1 or v[7]!=1 or v[8]>7 or
            any(v[9:]) or bool(v[1])!=(v[0]==5) or
            (v[0]==0 and any(v[n] for n in (1,2,3,4,5,6))) or
            (v[0]!=0 and not 0<v[2]<0xffffffff) or
            v[5]!=(1<<v[3])-1 or
            (v[0] in (3,4) and (v[3]!=3 or v[5]!=7)) or
            (v[0]==4 and v[6])):
        raise ValueError('Invalid native initial publication state')
    return dict(zip(('phase','error','epoch','member','status','verified','unsafe',
        'write_candidate','resumed_members','reserved0','reserved1','reserved2','reserved3','reserved4'),v))


def wait_published(device, prepared, *, timeout_seconds=300, progress=lambda state: None):
    """Observe only. A lost submission ACK never causes another publication."""
    if type(timeout_seconds) is not int or not 1<=timeout_seconds<=900:
        raise ValueError('Bound the native initial publication wait')
    if (not isinstance(prepared,dict) or not isinstance(prepared.get('proof'),dict) or
            prepared['proof'].get('physical_program_authority') is not False):
        raise ValueError('A complete independently read native proposal is required')
    epoch=prepared['proof']['epoch']
    deadline=time.monotonic()+timeout_seconds
    previous=None
    while time.monotonic()<deadline:
        current=publication_status(device.control(0xc0,0xc5,length=64))
        if current['phase']==0:
            raise RuntimeError('Publication was not observed; inspect the saved attempt without replay')
        if current['epoch']!=epoch or current['error'] or current['unsafe']:
            raise RuntimeError('Native initial publication stopped; inspect the saved attempt')
        if previous is not None and (current['member']<previous['member'] or
                current['phase']<previous['phase'] or
                current['resumed_members']!=previous['resumed_members']):
            raise ValueError('Native initial publication changed lifetime or regressed')
        progress(current)
        if current['phase']==4:
            # c4 is the immutable prepublication proposal, not a fresh physical
            # scan. Each member was independently read twice by the native owner;
            # cold Root selection still belongs to the later installation step.
            return dict(published=True,epoch=epoch,root_sha256=prepared['proof']['root_sha256'],
                publication=current,independent_cold_selection=False,installation_complete=False)
        previous=current
        time.sleep(.1)
    raise TimeoutError('Native initial publication wait ended; inspect without replay')
