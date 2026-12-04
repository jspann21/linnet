"""Build and bind a RAM-only copy bridge for an exact guarded SRAM source."""
import hashlib
import json
from pathlib import Path
import struct
import time
import zlib
from tools.studio.targets import ROOT
from tools.studio.build import run,toolchain

CAPACITY=0x3800
_PARAMETERS=b'LNN4CPY1'+struct.pack('<6I',1,32,0,0,0,0)
_PAYLOAD=hashlib.sha256(b'linnet-n58-bounded-ram-copy-payload-v1').digest()+bytes(CAPACITY-32)

def build(source_code,directory):
    """No USB access. The actual bound source bytes are required, not its ID."""
    if not isinstance(source_code,bytes) or not 256<=len(source_code)<=0xffb0:
        raise ValueError('Select the exact guarded SRAM return image')
    directory=Path(directory);directory.mkdir(exist_ok=False,parents=True)
    def array(value):return '{'+','.join(str(n) for n in value)+'}'
    source_sha=hashlib.sha256(source_code).digest()
    (directory/'ram_copy_build.h').write_text(
        f'#define LINNET_RAM_COPY_SOURCE_BYTES {len(source_code)}u\n'
        f'#define LINNET_RAM_COPY_SOURCE_SHA {array(source_sha)}\n'
        f'#define LINNET_RAM_COPY_CAPACITY {CAPACITY}u\n'
        f'#define LINNET_RAM_COPY_PARAMETERS {array(_PARAMETERS)}\n'
        f'#define LINNET_RAM_COPY_PAYLOAD {array(_PAYLOAD)}\n',encoding='ascii')
    sources=['targets/nano4g-n58s/bootstrap/os_entry.S',
             'targets/nano4g-n58s/bootstrap/ram_copy.c','hal/arm1176/state.c',
             'targets/nano4g-n58s/bootstrap/memory_probe.c',
             'boot/src/linnet_boot.c','boot/src/sha256.c']
    chain=toolchain()
    flags=['--target=arm-none-eabi','-mcpu=arm1176jzf-s','-marm','-ffreestanding',
           '-fno-builtin','-fno-stack-protector','-fno-unwind-tables',
           '-fno-asynchronous-unwind-tables','-ffunction-sections','-fdata-sections',
           '-Oz','-Wall','-Wextra','-Werror','-DLINNET_N58_SDRAM_RUNTIME',
           '-DLINNET_ARM1176_PHYSICAL_ONLY=1','-I'+str(ROOT),'-I'+str(ROOT/'boot/include'),'-I'+str(directory.resolve())]
    objects=[]
    for number,source in enumerate(sources):
        obj=directory/f'{number}.o'
        run([chain['compiler']['path'],*flags,'-c',ROOT/source,'-o',obj]);objects.append(obj)
    elf=directory/'bridge.elf';binary=directory/'bridge.bin'
    run([chain['linker']['path'],'-m','armelf','--gc-sections','-T',
         ROOT/'targets/nano4g-n58s/bootstrap/os_entry.ld','-o',elf,*objects])
    run([chain['objcopy']['path'],'-O','binary',elf,binary])
    code=binary.read_bytes()
    if not 32<=len(code)<=0x5000 or struct.unpack_from('<I',elf.read_bytes(),24)[0]!=0x22026000:
        raise ValueError('RAM copy bridge exceeds its isolated upper-SRAM window')
    if code.count(_PARAMETERS)!=1 or code.count(_PAYLOAD)!=1:
        raise ValueError('RAM copy bridge binding records are ambiguous')
    report=dict(format='linnet-n58-ram-copy-bridge-v1',target_id='nano4g-n58s',
        bytes=len(code),sha256=hashlib.sha256(code).hexdigest(),entry_address=0x22026000,
        source_bytes=len(source_code),source_sha256=source_sha.hex(),capacity=CAPACITY,
        parameters_offset=code.index(_PARAMETERS),payload_offset=code.index(_PAYLOAD),
        persistent_writes=False,memory_initialization=False,usb_owner=False,hardware_qualified=False)
    (directory/'bridge.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    return report,code

def bind(report,template,offset,data):
    """Bind one <=14KiB chunk; the caller must independently read back SDRAM."""
    if (report.get('format')!='linnet-n58-ram-copy-bridge-v1' or
            len(template)!=report.get('bytes') or hashlib.sha256(template).hexdigest()!=report.get('sha256') or
            report.get('capacity')!=CAPACITY or report.get('entry_address')!=0x22026000):
        raise ValueError('RAM copy template differs from its build report')
    if type(offset) is not int or offset<0 or offset&3 or not isinstance(data,bytes) or not data:
        raise ValueError('Select an aligned nonempty RAM copy extent')
    padded=data+bytes(-len(data)%4)
    if len(padded)>CAPACITY or offset>0x00400000-len(padded):
        raise ValueError('RAM copy extent exceeds the maintenance image window')
    p=report['parameters_offset'];d=report['payload_offset']
    if template[p:p+32]!=_PARAMETERS or template[d:d+CAPACITY]!=_PAYLOAD:
        raise ValueError('RAM copy binding offsets differ')
    header=b'LNN4CPY1'+struct.pack('<5I',1,32,offset,len(padded),zlib.crc32(padded))
    code=bytearray(template);code[p:p+32]=header+struct.pack('<I',zlib.crc32(header))
    code[d:d+CAPACITY]=padded+bytes(CAPACITY-len(padded))
    return bytes(code)

def stage(source_directory,bridge_directory,image,output,*,progress=lambda message:None):
    """Stage RAM without replacing C. Each handoff is sent once, then observed.

    Call only after an authenticated R-to-C return. This does not execute the
    staged image or grant it NAND authority. An uncertain chunk is never replayed.
    """
    from . import nano4_monitor as monitor
    from .apple_dfu import interfaces
    from .nano4_dfu import _location
    from tools.studio.installer import _save
    source,source_code=monitor._artifacts(source_directory)
    if (source.get('guarded_recovery_source') is not True or
            not {'ram-apple-handoff-payload','read-sdram'}<=set(source.get('capabilities',[]))):
        raise ValueError('RAM maintenance staging requires the guarded return source')
    folder=Path(bridge_directory);report=json.loads((folder/'bridge.json').read_text())
    template=(folder/'bridge.bin').read_bytes()
    if report.get('source_bytes')!=len(source_code) or report.get('source_sha256')!=hashlib.sha256(source_code).hexdigest():
        raise ValueError('RAM bridge authenticates another guarded source')
    if not isinstance(image,bytes) or not 64<=len(image)<=0x00400000:
        raise ValueError('Select a bounded maintenance RAM image')
    # Validate the entire template and all extents before opening USB.
    chunks=[(offset,image[offset:offset+CAPACITY]) for offset in range(0,len(image),CAPACITY)]
    for offset,data in chunks:bind(report,template,offset,data)
    output=Path(output)
    if output.exists():raise ValueError('Choose a fresh RAM staging receipt')
    rows=interfaces(pids=(monitor.PID,))
    if len(rows)!=1:raise RuntimeError('Expected one guarded SRAM source')
    location=_location(rows[0]['path'])
    state=dict(format='linnet-n58-guarded-ram-staging-v1',phase='selected',
        source_sha256=report['source_sha256'],image_sha256=hashlib.sha256(image).hexdigest(),
        image_bytes=len(image),persistent_writes=False,image_execution_attempted=False,
        automatic_mutation_replay=False,verified_bytes=0,location=location)
    def save(phase,**values):
        state.update(phase=phase,**values);_save(output,state,durable=True)
    def read(device,offset,size):
        return device.control(0xc0,0x78,value=offset&65535,index=offset>>16,length=size)
    def connected():
        rows=interfaces(pids=(monitor.PID,))
        if len(rows)!=1 or _location(rows[0]['path'])!=location:raise OSError('Guarded source USB location changed')
        return monitor.connect(source['build_id'])[0]
    def shell(device,expected):
        raw=device.control(0xc0,0x7b,length=64)
        if len(raw)!=64 or raw[:8]!=b'LNN4AUT1' or struct.unpack_from('<I',raw,8)[0]!=expected:
            raise ValueError('Guarded source is not at the expected returned shell boundary')
        record=read(device,0x01fff100,16)
        if record!=struct.pack('<4I',0x31524e4c,0x22000050,len(source_code),zlib.crc32(source_code)):
            raise ValueError('Guarded source retained certificate differs')
    save('selected')
    try:
        for number,(offset,data) in enumerate(chunks):
            code=bind(report,template,offset,data)
            with connected() as device:
                shell(device,14 if number==0 else 15)
                monitor._hardware_idle(device,source)
                monitor.upload(device,code)
                save('copy-attempted',offset=offset,chunk_bytes=len(data),chunk_sha256=hashlib.sha256(data).hexdigest())
                try:device.control(0x40,0x60,value=zlib.crc32(code)&65535,index=zlib.crc32(code)>>16)
                except (OSError,TimeoutError):pass # Observe the same attempted copy; never resend it.
            deadline=time.monotonic()+60
            while True:
                try:
                    with connected() as device:
                        shell(device,15)
                        padded=(len(data)+3)&~3
                        actual=b''.join(read(device,offset+at,min(64,padded-at)) for at in range(0,padded,64))
                    break
                except (OSError,RuntimeError,ValueError) as error:
                    if time.monotonic()>=deadline:raise TimeoutError('RAM copy return was not observed; inspect without replay: '+str(error))
                    time.sleep(.1)
            if actual!=data+bytes(-len(data)%4):raise ValueError('Independent RAM copy readback differs; do not replay')
            save('chunk-verified',verified_bytes=offset+len(data))
            progress(f'Maintenance RAM staged: {offset+len(data)} of {len(image)} bytes')
        save('complete',passed=True)
        return state
    except Exception as error:
        save('inspection-required',detail=str(error));raise
