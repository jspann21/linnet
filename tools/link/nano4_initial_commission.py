"""One fixed native commissioning request; no imported plan or raw commands."""
import struct
import time

PENDING=0xffffffff
REFUSED=0xfffffffe
DONE=24
FAILED=25
NAMES=('phase','error','epoch','read_sequence','stage_phase','index','cloned_pages',
       'successor_mask','last_status','erase_attempts','retired_mask','unsafe','file_index','complete')


def status(wire):
    if not isinstance(wire,bytes) or len(wire)!=64 or wire[:8]!=b'LNN4ICM1':
        raise ValueError('Invalid native commissioning status')
    v=struct.unpack_from('<14I',wire,8)
    if (v[0] not in (*range(26),PENDING,REFUSED) or v[1]>43 or v[2]==0xffffffff or
            v[3]==0xffffffff or v[4]>15 or v[5]>0x400000 or v[6]>128 or v[7]>255 or
            v[7]&(v[7]+1) or v[9] not in (0,1,3) or v[10] not in (0,1,3) or
            v[11]>1 or v[12]>9 or v[13]>1 or bool(v[13])!=(v[0]==DONE) or
            v[0]==0 and any(v[1:]) or v[0] and not v[2] or
            v[0] in (FAILED,REFUSED) and not v[1] or
            v[0] not in (FAILED,REFUSED) and (v[1] or v[11]) or
            v[0] in (PENDING,REFUSED) and (any(v[3:]) or v[0]==REFUSED and v[1]>3)):
        raise ValueError('Inconsistent native commissioning state')
    if v[0]==DONE and (v[6],v[7],v[9],v[10],v[11],v[12])!=(128,255,3,3,0,9):
        raise ValueError('Incomplete native commissioning completion proof')
    return dict(zip(NAMES,v))


def read_status(device):
    return status(device.control(0xc0,0xc7,length=64))


def begin(device,prepared):
    """Submit once after the caller durably journals its attempt.

    A missing ACK never authorizes another submission. The native constructor
    independently derives and rechecks every address, payload and fresh lease.
    """
    from tools.link.nano4_initial_root import status as preparation_status
    if (not isinstance(prepared,dict) or prepared.get('state',{}).get('reserved')!=3 or
            prepared.get('proof',{}).get('physical_program_authority') is not False or
            prepared.get('initial_relocation',{}).get('native_read_only') is not True or
            prepared['initial_relocation'].get('write_authority') is not False):
        raise ValueError('A complete native fixed-plan observation is required')
    live=preparation_status(device.control(0xc0,0xc3,length=64))
    if (live!=prepared['state'] or live['phase']!=9 or live['error'] or not live['ready'] or
            read_status(device)['phase']!=0):
        raise ValueError('Native preparation changed or commissioning already started; inspect without replay')
    device.control(0x40,0xc7,value=0x4c4e)


def wait_complete(device,prepared,*,timeout_seconds=1800,progress=lambda value:None):
    """Observe only; no Begin, erase, program or mutation retry occurs here."""
    if type(timeout_seconds) is not int or not 1<=timeout_seconds<=3600:
        raise ValueError('Bound the native commissioning wait')
    epoch=prepared['proof']['epoch']
    if not 0<epoch<0xfffffffe:raise ValueError('Invalid original native mapper epoch')
    deadline=time.monotonic()+timeout_seconds;previous=None
    while time.monotonic()<deadline:
        current=read_status(device);progress(current)
        if current['phase'] in (0,FAILED,REFUSED) or current['error'] or current['unsafe']:
            raise RuntimeError('The Nano storage repair stopped. Diagnostics are saved; inspect the accepted operation without retrying it.')
        if current['epoch'] not in (epoch,epoch+1):
            raise ValueError('Native commissioning changed mapper lifetime')
        if previous is not None and (
                current['epoch']<previous['epoch'] or current['read_sequence']<previous['read_sequence'] or
                current['cloned_pages']<previous['cloned_pages'] or
                current['successor_mask']|previous['successor_mask']!=current['successor_mask'] or
                current['erase_attempts']|previous['erase_attempts']!=current['erase_attempts'] or
                current['retired_mask']|previous['retired_mask']!=current['retired_mask']):
            raise ValueError('Native commissioning regressed or changed its accepted lifetime')
        if current['complete']:
            if current['epoch']!=epoch+1:raise ValueError('Native commissioning lacks fresh mapper discovery')
            return dict(complete=True,native=current,files_verified=True,Recovery_verified=True,
                original_source_preserved=True,Apple_boot_preimages_restored=True,
                Root_published=False,installation_complete=False,independent_cold_verification=False)
        previous=current;time.sleep(.1)
    raise TimeoutError('The Nano storage repair is still unconfirmed. Inspect the saved operation without replaying it.')
