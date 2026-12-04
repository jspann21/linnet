"""Isolated RAM namespace owners, separate from the installed recovery image."""
import hashlib
import json
import os
from pathlib import Path
import struct
import time
import zlib

def retirement_status(device):
    raw=device.control(0xc0,0xd4,length=64)
    if (len(raw)!=64 or raw[:8]!=b'LNN4QRT1' or
            struct.unpack_from('<I',raw,8)[0]!=1 or
            zlib.crc32(raw[:60])!=struct.unpack_from('<I',raw,60)[0]):
        raise ValueError('Invalid metadata retirement observation')
    flags=struct.unpack_from('<I',raw,12)[0]
    if flags&~31 or flags&16:raise ValueError('Metadata retirement has unsafe state')
    old,new=struct.unpack_from('<QQ',raw,16)
    weak,ce,block,committed,epoch,mask,count=struct.unpack_from('<7I',raw,32)
    if (not epoch or flags&2 and (not flags&1 or mask!=7) or
            flags&8 and (flags!=15 or not old or new<=old or weak>=80 or ce>=4 or
                         block>=8192 or not count or count>73)):
        raise ValueError('Metadata retirement proof is incomplete')
    return dict(flags=flags,complete=bool(flags&8),old_lease=old,new_lease=new,
        weak_unit=weak,ce=ce,block=block,committed_pages=committed,source_epoch=epoch,
        verified_lease_mask=mask,retired_count=count)

def read_media_page(device,page):
    """Read one frozen media-relative page; slice zero performs a fresh read."""
    if type(page) is not int or not 0<=page<0x4000000:
        raise ValueError('Select a bounded frozen media page')
    data=bytearray()
    for chunk in range(64):
        selector=(page<<6)|chunk
        value=device.control(0xc0,0xd3,value=selector&65535,index=selector>>16,length=64)
        if len(value)!=64:raise ValueError('Truncated frozen media page')
        data.extend(value)
    return bytes(data)

def read_physical_page(device, ce, row, physical_bytes):
    """Read one frozen raw page once, without retries or ECC admission.

    The isolated read-only RAM owner checks actual geometry and source epoch.
    Slice zero starts a fresh physical read; no slice supplies write authority.
    """
    if (type(ce) is not int or not 0 <= ce < 4 or type(row) is not int or
            not 0 <= row < 0x100000 or type(physical_bytes) is not int or
            physical_bytes not in (4224, 4314)):
        raise ValueError('Select bounded frozen physical-page geometry')
    data = bytearray()
    for offset in range(0, physical_bytes, 64):
        selector = (((ce << 20) | row) << 7) | (offset // 64)
        size = min(64, physical_bytes - offset)
        chunk = device.control(0xc0, 0xd5, value=selector & 65535,
                               index=selector >> 16, length=size)
        if len(chunk) != size:
            raise ValueError('Truncated frozen physical page')
        data.extend(chunk)
    return bytes(data)


def decode(raw):
    if (len(raw)!=576 or raw[:8]!=b'LNN4MNT1' or
            zlib.crc32(raw[:572])!=struct.unpack_from('<I',raw,572)[0]):
        raise ValueError('Invalid frozen maintenance report')
    version,size,flags,phase,error,epoch,lo,hi,boot,ownership,masks,confirmed,candidate,pending=struct.unpack_from('<14I',raw,8)
    if (version!=1 or size!=576 or flags!=31 or phase!=7 or error or not epoch or
            not lo and not hi or ownership!=3 or masks!=0x707 or
            confirmed not in (0,1,255) or candidate not in (0,1,255) or pending>1):
        raise ValueError('Maintenance namespace is not a complete frozen ACTIVE view')
    names=('installation_id','root_sha256','recovery_build','recovery_sha256','map_sha256',
           'base_sha256','head_sha256','build_id','mapping_sha256')
    result=dict(zip(names,(raw[64+32*n:96+32*n].hex() for n in range(9))))
    if any(result[k] in ('00'*32,'ff'*32) for k in names if k!='head_sha256') or result['build_id']==result['recovery_build']:
        raise ValueError('Maintenance owner or installed binding is missing')
    values=struct.unpack_from('<14I',raw,352)
    keys=('base_bytes','logical_blocks','legacy_logs','free_groups','sequence','protected_blocks',
          'merge_pin_groups','merge_reserve_groups','committed_pages','head_generation','snapshot_parts',
          'physical_reads','corrected_bits','lease_low')
    result.update(zip(keys,values));result['lease_number']=result.pop('lease_low')|(struct.unpack_from('<I',raw,408)[0]<<32)
    result.update(root_generation=lo|(hi<<32),boot_generation=boot,source_epoch=epoch,
        confirmed_slot=confirmed,candidate_slot=candidate,attempt_pending=bool(pending),root_masks=masks,
        section_entries=list(struct.unpack_from('<12I',raw,416)),section_bytes=list(struct.unpack_from('<12I',raw,464)),
        recovery_bytes=struct.unpack_from('<I',raw,512)[0],map_bytes=struct.unpack_from('<I',raw,516)[0],
        init_sha256=raw[520:552].hex(),read_only=True,persistent_writes=False)
    if (not 132<=result['base_bytes']<=0x100000 or not 132<=result['map_bytes']<=0x100000 or
            not 132<=result['recovery_bytes']<=0x100080 or raw[412:416]!=bytes(4) or raw[552:572]!=bytes(20)):
        raise ValueError('Maintenance artifact bounds or reserved fields differ')
    return result

def observe(device,*,expected_build,expected_storage):
    """Read the full frozen report twice; no mode change or NAND I/O."""
    def read():
        return b''.join(device.control(0xc0,0xd0,index=page,length=64) for page in range(9))
    first=read();second=read()
    if first!=second:raise ValueError('Frozen maintenance report changed between independent reads')
    result=decode(first)
    if result['build_id']!=expected_build:raise ValueError('Unexpected maintenance owner')
    for key in ('installation_id','root_sha256','root_generation','boot_generation','recovery_build','recovery_sha256'):
        expected=expected_storage.get(key,expected_storage.get('recovery_build_id') if key=='recovery_build' else None)
        if result[key]!=expected:raise ValueError('Frozen maintenance '+key+' differs from selected recovery')
    return result,first

def dump(device,directory,*,expected_build,expected_storage,control_audit=False,data_index=False,lease_export=False,root_export=False):
    """Export only the native owner's immutable, internally recovered records."""
    from tools.studio.installer import _save
    directory=Path(directory);directory.mkdir(exist_ok=False)
    result,original=observe(device,expected_build=expected_build,expected_storage=expected_storage)
    (directory/'inventory.bin').write_bytes(original)
    artifacts=[(1,'BASE.bin',result['base_bytes'],result['base_sha256']),
               (3,'INIT.bin',4096,result['init_sha256']),(4,'RECOVERY-MAP.bin',result['map_bytes'],result['map_sha256'])]
    if result['head_generation']:artifacts.append((2,'HEAD.bin',4096,result['head_sha256']))
    if data_index:
        units=result['section_entries'][8]
        if not 1<=units<=80:raise ValueError('Frozen DATA unit count is invalid')
        artifacts.append((5,'DATA-INDEX.bin',units*128*8,None))
    if lease_export:artifacts.append((6,'LEASE.bin',4096,None))
    if root_export:artifacts.append((7,'ROOT.bin',4096,result['root_sha256']))
    state=dict(format='linnet-n58-readonly-maintenance-export-v1',phase='reading',inventory=result,
        persistent_writes=False,passed=False,files={})
    journal=directory/'receipt.json';_save(journal,state,durable=True)
    def read(artifact,size):
        data=bytearray()
        for offset in range(0,size,64):
            count=min(64,size-offset)
            value=device.control(0xc0,0xd1,value=offset&65535,index=artifact|((offset>>16)<<8),length=count)
            if len(value)!=count:raise ValueError('Truncated frozen maintenance artifact')
            data.extend(value)
        return bytes(data)
    try:
        for artifact,name,size,digest in artifacts:
            first=read(artifact,size);second=read(artifact,size)
            if first!=second or digest is not None and hashlib.sha256(first).hexdigest()!=digest:
                raise ValueError('Independent frozen '+name+' reads/hash differ')
            if artifact==5:
                entries=list(struct.iter_unpack('<II',first))
                live=[entry for entry in entries if entry!=(0xffffffff,0xffffffff)]
                if (len(live)!=result['committed_pages'] or len(set(live))!=len(live) or
                        any(0xffffffff in entry for entry in live)):
                    raise ValueError('Frozen DATA index membership differs from physical inventory')
                digest=hashlib.sha256(first).hexdigest()
            if artifact==6:
                if (first[:8]!=b'LNN4WLS1' or struct.unpack_from('<IIQ',first,8)!=(1,512,result['lease_number']) or
                        zlib.crc32(first[:4092])!=struct.unpack_from('<I',first,4092)[0] or
                        first[40:72].hex()!=result['installation_id'] or first[104:136].hex()!=result['init_sha256'] or
                        first[168:200].hex()!=result['base_sha256']):
                    raise ValueError('Frozen lease binding differs from the recovered namespace')
                digest=hashlib.sha256(first).hexdigest()
            with (directory/name).open('xb') as stream:stream.write(first);stream.flush();os.fsync(stream.fileno())
            state['files'][name]=dict(bytes=size,sha256=digest);_save(journal,state,durable=True)
        if control_audit:
            first=device.control(0xc0,0xd2,length=64);second=device.control(0xc0,0xd2,length=64)
            if (first!=second or len(first)!=64 or first[:8]!=b'LNN4CTA1' or
                    zlib.crc32(first[:60])!=struct.unpack_from('<I',first,60)[0]):
                raise ValueError('Independent fresh controller audit differs')
            values=struct.unpack_from('<13I',first,8)
            base=(directory/'BASE.bin').read_bytes()
            controls=[struct.unpack_from('<H',base,72+2*n)[0] for n in range(3)]
            if (values[0] not in (2,3) or values[1:4]!=(0,1,512) or
                    list(values[4:10:2])!=controls or any(v>512 for v in values[5:10:2]) or
                    values[10]!=struct.unpack_from('<I',base,56)[0] or
                    values[12]!=sum(512-v for v in values[5:10:2])):
                raise ValueError('Fresh controller capacity differs from the frozen BASE')
            with (directory/'CONTROL-TAIL.bin').open('xb') as stream:
                stream.write(first);stream.flush();os.fsync(stream.fileno())
            state['controller_tail']=dict(phase=values[0],controls=controls,
                append_pages=list(values[5:10:2]),remaining_pages=values[12],
                commit_page=values[10],latest_page=values[11],persistent_write_authority=False)
            state['files']['CONTROL-TAIL.bin']=dict(bytes=64,sha256=hashlib.sha256(first).hexdigest())
            _save(journal,state,durable=True)
        _,final=observe(device,expected_build=expected_build,expected_storage=expected_storage)
        if final!=original:raise ValueError('Frozen namespace changed during export')
        state.update(phase='complete',passed=True);_save(journal,state,durable=True);return state
    except Exception as error:
        state.update(phase='inspection-required',detail=str(error));_save(journal,state,durable=True);raise

def launch(source_directory,bridge_directory,build_report,directory,*,expected_storage,
           progress=lambda message:None,timeout=1800,frozen_reader=None,retirement=False):
    """Stage one explicitly selected owner, export its view and return to C.

    Requires the selected installed R's fresh state and its completed return to
    the guarded source. The read-only role never writes NAND; the retirement
    role is separately Root-bound. Entry and return each have a durable one-shot
    boundary, and neither role replaces installed R.
    """
    from . import nano4_monitor as monitor,nano4_native_os as native,nano4_ram_staging as staging
    from .nano4_recovery_installation import inspect as inspect_installation
    from .nano4_dfu import _location
    from .apple_dfu import interfaces,AppleDFU
    from tools.studio.installer import _save
    source,source_code=monitor._artifacts(source_directory)
    report,image,readonly_bytes=native._image(build_report)
    cold_cache=report.get('native_maintenance_cold_recovery_cache',False)
    if type(cold_cache) is not bool or cold_cache and retirement:
        raise ValueError('Cold recovery cache is restricted to read-only RAM maintenance')
    if (type(retirement) is not bool or
            report.get('native_maintenance_candidate') is not True or report.get('kind')!='boot' or
            report.get('native_maintenance_role')!=('retire-corrected-head' if retirement else 'read-only-current-namespace') or
            report.get('native_maintenance_persistent_writes') is not retirement or
            bool(report.get('native_recovery_write_candidate'))!=retirement or report.get('native_standalone_boot_candidate') or
            report.get('native_recovery_link_candidate') or source.get('guarded_recovery_source') is not True):
        raise ValueError('Select the explicitly matched isolated maintenance owner and guarded source')
    if retirement and (report.get('native_maintenance_retire_root_sha256')!=expected_storage.get('root_sha256') or
                       report.get('native_maintenance_lease_export') is not True):
        raise ValueError('Metadata retirement must bind the exact selected Root and export its lease')
    marker=b'LN58INS2'
    if source_code.count(marker)!=1:raise ValueError('Guarded source has no unique installation binding')
    at=source_code.index(marker);binding=inspect_installation(source_code[at:at+256])
    for key in ('installation_id','recovery_build','recovery_sha256'):
        expected=expected_storage.get(key,expected_storage.get('recovery_build_id') if key=='recovery_build' else None)
        if binding[key]!=expected:raise ValueError('Guarded source '+key+' differs from selected installed recovery')
    if type(timeout) is not int or not 1<=timeout<=3600:
        raise ValueError('Select a maintenance observation deadline between one and3600 seconds')
    bridge=Path(bridge_directory);bridge_report=json.loads((bridge/'bridge.json').read_text())
    staging.bind(bridge_report,(bridge/'bridge.bin').read_bytes(),0,image[:staging.CAPACITY])
    if bridge_report.get('source_sha256')!=hashlib.sha256(source_code).hexdigest():
        raise ValueError('RAM staging bridge authenticates another source')
    directory=Path(directory);directory.mkdir(exist_ok=False)
    entry=native._entry(image,directory/'entry',source_code,maintenance_source_build=source['build_id'])
    state=dict(format='linnet-n58-retirement-maintenance-launch-v1' if retirement else 'linnet-n58-readonly-maintenance-launch-v1',phase='selected',passed=False,
        build_id=report['build_id'],source_sha256=hashlib.sha256(source_code).hexdigest(),
        image_sha256=hashlib.sha256(image).hexdigest(),expected_storage=expected_storage,
        persistent_writes=retirement,installed_recovery_replaced=False,automatic_mutation_replay=False,
        cold_recovery_cache_allowed=cold_cache)
    journal=directory/'receipt.json'
    def save(phase,**values):state.update(phase=phase,**values);_save(journal,state,durable=True)
    save('selected')
    rows=interfaces(pids=(monitor.PID,))
    if len(rows)!=1:raise RuntimeError('Expected one returned guarded source')
    location=_location(rows[0]['path'])
    try:
        device,_=monitor.connect(source['build_id'])
        with device:
            status=device.control(0xc0,0x7b,length=64)
            if len(status)!=64 or status[:8]!=b'LNN4AUT1' or struct.unpack_from('<I',status,8)[0]!=14:
                raise ValueError('Maintenance requires a completed authenticated return to C')
            def retained_image(offset):
                return b''.join(native._read(device,0x78,offset+n,min(64,binding['recovery_bytes']-n))
                    for n in range(0,binding['recovery_bytes'],64))
            retained=retained_image(0x1200000);cache_address=0x09200000
            if hashlib.sha256(retained).hexdigest()!=binding['recovery_sha256'] and cold_cache:
                retained=retained_image(0x800000);cache_address=0x08800000
            if hashlib.sha256(retained).hexdigest()!=binding['recovery_sha256']:
                raise ValueError('Retained installed R differs from original INS2')
        save('installed-recovery-cache-verified',installed_R_cache_source=cache_address,
             RAM_cache_reconstruction_required=cache_address==0x08800000)
        save('staging-attempted',location=location)
        staged=staging.stage(source_directory,bridge_directory,image,directory/'staging.json',progress=progress)
        if not staged.get('passed'):raise ValueError('RAM staging did not independently verify every byte')
        device,_=monitor.connect(source['build_id'])
        with device:
            status=device.control(0xc0,0x7b,length=64)
            if len(status)!=64 or status[:8]!=b'LNN4AUT1' or struct.unpack_from('<I',status,8)[0]!=15:
                raise ValueError('RAM staging did not return to the expected shell')
            monitor.upload(device,entry)
            save('entry-attempted')
            crc=zlib.crc32(entry)
            try:device.control(0x40,0x60,value=crc&65535,index=crc>>16)
            except (OSError,TimeoutError) as error:save('entry-ack-uncertain',detail=str(error))
        execution=native.observe(report,image,readonly_bytes,wait_seconds=120,
            expected_location=location,monitor=(source,source_code))
        save('isolated-owner-observed' if retirement else 'read-only-owner-observed',execution=execution)
        deadline=time.monotonic()+timeout;last=None
        while time.monotonic()<deadline:
            rows=interfaces(pids=(monitor.PID,))
            if len(rows)!=1 or _location(rows[0]['path'])!=location:
                time.sleep(.2);continue
            with AppleDFU(rows[0]['path'],pids=(monitor.PID,)) as device:
                hello=device.control(0xc0,0xa0,length=64)
                if len(hello)!=64 or hello[:8]!=b'LNN4BT01' or hello[8:40].hex()!=report['build_id']:
                    raise ValueError('Read-only maintenance owner changed')
                status=device.control(0xc0,0xbb,index=0,length=64)
                if len(status)!=64 or status[:8]!=b'LNN4RC01':raise ValueError('Maintenance recovery observation differs')
                phase,error=struct.unpack_from('<2I',status,8)
                if error or phase==8:raise RuntimeError('Read-only maintenance admission stopped: '+str(error))
                if phase!=last:
                    save('recovering-namespace',recovery_phase=phase);progress('Namespace phase '+str(phase));last=phase
                if phase==7:
                    retired=retirement_status(device) if retirement else None
                    if retirement and not retired['complete']:
                        raise ValueError('Metadata owner became ready without completed retirement')
                    exported=dump(device,directory/'namespace',expected_build=report['build_id'],expected_storage=expected_storage,
                        control_audit=report.get('native_maintenance_control_audit') is True,
                        data_index=report.get('native_maintenance_data_index') is True,
                        lease_export=report.get('native_maintenance_lease_export') is True,
                        root_export=report.get('native_maintenance_root_export') is True)
                    if retirement:
                        lease=(directory/'namespace/LEASE.bin').read_bytes()
                        unit=retired['weak_unit'];bits=lease[232:242]
                        if (exported['inventory']['lease_number']!=retired['new_lease'] or
                                exported['inventory']['committed_pages']!=retired['committed_pages'] or
                                exported['inventory']['head_generation'] or
                                not bits[unit>>3]&(1<<(unit&7)) or
                                sum(v.bit_count() for v in bits)!=retired['retired_count'] or
                                unit in struct.unpack_from('<3H',lease,32) or retirement_status(device)!=retired):
                            raise ValueError('Fresh recovered namespace does not prove the selected retirement')
                        save('retirement-verified',retirement=retired)
                    if frozen_reader is not None:
                        if report.get('native_maintenance_media_read') is not True:
                            raise ValueError('Selected maintenance owner has no frozen media reader')
                        frozen_reader(device,exported,directory/'namespace')
                        _,final=observe(device,expected_build=report['build_id'],expected_storage=expected_storage)
                        if final!=(directory/'namespace'/'inventory.bin').read_bytes():
                            raise ValueError('Frozen namespace changed during media preservation')
                    break
            time.sleep(.2)
        else:raise TimeoutError('Read-only namespace did not finish; inspect without replay')
        save('namespace-exported',export=exported)
        save('return-attempted')
        returned=native.return_to_monitor(source_directory,build_report,directory/'return.json')
        save('complete',passed=True,returned=returned,guarded_source_idle=True)
        return state
    except Exception as error:
        save('inspection-required',detail=str(error));raise
