"""Stage a stock Nano installation after verifying the Apple boot inventory."""
import hashlib
import json
import os
from pathlib import Path

from tools.studio import nano4_native_initial_cache as initial
from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save

FORMAT='linnet-n58-native-predecessor-preflight-v1'


def _sha(data):return hashlib.sha256(data).hexdigest()


def _partial(path,maximum):
    cache._guard(path)
    if not path.is_file() or not 0<=path.stat().st_size<=maximum:
        raise ValueError('Invalid native partial staging extent')
    with path.open('rb') as reader:data=reader.read(maximum+1)
    if len(data)>maximum:raise ValueError('Native staging file changed during read')
    return data


def _expected(files,geometry):
    from tools.link.nano4_image import encode_boot_block
    def encoded(data):return encode_boot_block(data,page_bytes=4096,spare_bytes=geometry['spare_bytes'],pages_per_block=128)
    apple=files['apple/boot.img1'];canonical=encoded(apple)
    stride=4096+geometry['spare_bytes'];rows=(len(apple)+1535)//1536
    prefix=canonical[:rows*stride]+b'\xff'*((128-rows)*stride)
    return [canonical,*[prefix]*3]


def inspect_stock(preparation,output):
    """Read-only complete four-bank inventory before changing the USB mode."""
    from tools.link.nano4_vfl import inspect
    from tools.link.nano4_boot_backup import _block
    from tools.link.nano4_boot_install import _write_fresh
    from tools.link.apple_dfu import interfaces
    from tools.link.nano4_dfu import _location
    selected=initial.inputs(preparation);files=selected['files']
    rows=interfaces(pids=(0x1225,))
    if len(rows)!=1:raise ValueError('Connect exactly one Nano for native initial inspection')
    location=_location(rows[0]['path'])
    directory=Path(output);cache._guard(directory);directory.mkdir(parents=True,exist_ok=False)
    # The selected prebuilt inspector must already execute; inspect performs its
    # build/nonce handshake and independent physical reads before returning.
    observed=inspect(initial._path(preparation).parent/'artifacts/inspection',directory/'physical')
    banks=observed['banks']
    if [b['bank'] for b in banks]!=[0,1,2,3]:raise ValueError('All four Nano NAND CEs are required')
    geometry=banks[0]['geometry']
    if (geometry['page_bytes']!=4096 or geometry['pages_per_block']!=128 or geometry['spare_bytes'] not in (128,218) or
            any(b['geometry']!=geometry or b['chip_id']!=banks[0]['chip_id'] or
                not b['independent_reads_match'] or b['latest_context']['ways']!=1 or
                not b['latest_context']['block_zero_listed_in_pool'] or
                b['latest_context']['block_zero_in_ring'] for b in banks)):
        raise ValueError('Stock Nano boot ownership differs from the inspected profile')
    expected=_expected(files,geometry);hashes=[]
    for bank in range(4):
        actual=_block(directory/'physical',bank,geometry)
        if actual!=expected[bank] or _sha(actual)!=banks[bank]['boot_block_sha256']:
            raise ValueError('Preserve boot bank '+str(bank)+'; native installation requires three authenticated Apple prefixes with erased tails')
        # Root/NativeWAL ownership is absent only after the entire secondary
        # blocks match the canonical Apple prefix and physically erased tails.
        _write_fresh(directory/f'bank-{bank}.raw',actual);hashes.append(_sha(actual))
    result=dict(format=FORMAT,phase='verified',package_sha256=selected['ready']['package_sha256'],
        installation_id=selected['ready']['installation_id'],usb_location=location,geometry=geometry,
        boot_sha256=hashes,persistent_writes=False,native_namespace_absent=True,installation_complete=False)
    _save(directory/'preflight.json',result,durable=True);return str(directory/'preflight.json')


def _preflight(path,selected):
    path=Path(path);cache._guard(path)
    if path.name!='preflight.json':raise ValueError('Select the complete native predecessor preflight')
    state=json.loads(cache._read(path,65536))
    if (state.get('format')!=FORMAT or state.get('phase')!='verified' or
            state.get('package_sha256')!=selected['ready']['package_sha256'] or
            state.get('installation_id')!=selected['ready']['installation_id'] or
            state.get('persistent_writes') is not False or state.get('native_namespace_absent') is not True):
        raise ValueError('Predecessor preflight belongs to a different native installation')
    expected=_expected(selected['files'],state['geometry'])
    if state.get('boot_sha256')!=[_sha(data) for data in expected]:
        raise ValueError('Predecessor boot identities differ from the exact selected package')
    for n,data in enumerate(expected):
        if cache._read(path.parent/f'bank-{n}.raw',len(data))!=data:
            raise ValueError('Complete predecessor boot backup changed')
    return state


def stage(preparation,identity,preflight,output,*,progress=lambda message:None):
    """Back up all predecessors, then publish exact fixed-capacity native files.

    Apple owns the FTL during this step. No Root/NAND command is issued here.
    Resume revalidates complete old/new bytes and keeps unrelated library files.
    """
    from tools.content.media_volume import refresh
    from tools.content.guard import guard_volume,guarded_path
    from tools.content.publish import _exclusive
    from tools.studio.nano4_setup import _apple_location
    from tools.studio.storage import record
    from tools.studio.startup_default import _encode
    selected=initial.inputs(preparation);files=selected['files'];proof=_preflight(preflight,selected)
    identity=refresh(identity)
    if (identity.get('target_id')!='nano4g-n58s' or identity.get('usb_vid_pid')!='05AC:1263' or
            _apple_location(identity.get('usb_pnp_id',''))!=proof['usb_location']):
        raise ValueError('The Apple media volume is not the inspected Nano')
    root=Path(identity['root']);system=root/'.LINNET';directory=Path(output)
    cache._guard(directory);directory.mkdir(parents=True,exist_ok=True);journal=directory/'files.json'
    keys=('target_id','disk_serial','disk_unique_id','disk_bytes','partition_offset','partition_bytes',
          'sector_bytes','volume_unique_id','volume_serial','filesystem','usb_vid_pid')
    target={key:identity[key] for key in keys}
    def guard():
        guard_volume(identity);guarded_path(system,root)
        if system.exists() and not system.is_dir():raise ValueError('Existing .LINNET is not a directory')
    # Existing settings and scratch/work data are preserved. Missing fixed files
    # receive valid initial records/allocated zero capacity through Apple.
    desired={'OS0.LOS':files['os/OS0.LOS'].ljust(0x400000,b'\0'),
        'OS1.LOS':bytes(0x400000),'RECOVERY.LOS':files['loader/recovery/RECOVERY.LOS']}
    if selected.get('apple_predecessor') and not (system/'LIBRARY.PDB').exists():
        from tools.studio.nano4_stock import empty_library
        desired['LIBRARY.PDB']=empty_library()
    defaults={'STATE0.BIN':record(b''),'STATE1.BIN':record(b''),'SCRATCH.BIN':bytes(0x400000),'WORK.BIN':bytes(65536)}
    with _exclusive(identity),cache._exclusive(directory):
        guard()
        for name,default in defaults.items():
            path=system/name;guarded_path(path,root)
            data=cache._read(path,0x400000) if path.exists() else default
            if (name.startswith('STATE') and len(data)!=512) or (name=='SCRATCH.BIN' and len(data)!=0x400000) or (name=='WORK.BIN' and (len(data)<512 or len(data)%512)):
                raise ValueError('Preserve the differently sized native fixed file: '+name)
            if name.startswith('STATE'):
                import struct
                magic,reserved,generation,length=struct.unpack_from('<4sIII',data)
                if magic!=b'STAT' or reserved or not generation or length>480 or data!=record(data[28:28+length],generation):
                    raise ValueError('Preserve the invalid saved settings record: '+name)
            desired[name]=data
        startup=system/'STARTUP.CFG'
        guarded_path(startup,root)
        desired[startup.name]=_encode(identity['target_id'],'linnet')
        resuming=journal.exists()
        state=json.loads(cache._read(journal,65536)) if resuming else None
        if isinstance(state,dict) and isinstance(state.get('files'),dict):
            # Preserve the initial inventory when this transaction created
            # the canonical empty catalogue and it now exists on the volume.
            if selected.get('apple_predecessor') and 'LIBRARY.PDB' in state['files']:
                from tools.studio.nano4_stock import empty_library
                desired['LIBRARY.PDB']=empty_library()
        inventory={name:dict(bytes=len(data),sha256=_sha(data)) for name,data in desired.items()}
        if resuming:
            if not isinstance(state,dict):
                raise ValueError('Invalid saved native file staging')
            if (state.get('format')!='linnet-n58-native-initial-files-v1' or state.get('device')!=target or
                    state.get('package_sha256')!=selected['ready']['package_sha256'] or
                    state.get('installation_id')!=selected['ready']['installation_id'] or
                    state.get('files')!=inventory or state.get('preflight_sha256')!=_sha(cache._read(preflight,65536)) or
                    state.get('native_nand_writes') is not False or state.get('installation_complete') is not False or
                    state.get('phase') not in ('predecessors-backed-up','native-files-published-verified',
                        *('writing-'+name for name in desired),*('verified-'+name for name in desired)) or
                    not isinstance(state.get('verified'),list) or len(set(state['verified']))!=len(state['verified']) or
                    any(name not in desired for name in state['verified']) or
                    not isinstance(state.get('predecessors'),dict) or set(state['predecessors'])!=set(desired)):
                raise ValueError('Saved native file staging differs from its device and exact package')
        else:
            predecessors={}
            for name in desired:
                path=system/name;guarded_path(path,root)
                if not path.exists():predecessors[name]=None;continue
                old=cache._read(path,0x400000);backup=directory/(name+'.before')
                cache._write_exact(backup,old);predecessors[name]=dict(bytes=len(old),sha256=_sha(old))
            state=dict(format='linnet-n58-native-initial-files-v1',phase='predecessors-backed-up',device=target,
                package_sha256=selected['ready']['package_sha256'],installation_id=selected['ready']['installation_id'],
                preflight_sha256=_sha(cache._read(preflight,65536)),files=inventory,predecessors=predecessors,
                verified=[],native_nand_writes=False,transport='Windows filesystem through Apple firmware',installation_complete=False)
            _save(journal,state,replace=False,durable=True)
        # Every predecessor and every target is checked before any media write.
        for name,data in desired.items():
            prior=state['predecessors'][name]
            if prior is not None:
                old=cache._read(directory/(name+'.before'),0x400000)
                if dict(bytes=len(old),sha256=_sha(old))!=prior:raise ValueError('Native file backup changed')
            path=system/name;temporary=system/(name+'.NEW');guarded_path(path,root);guarded_path(temporary,root)
            actual=cache._read(path,0x400000) if path.exists() else None
            if (None if actual is None else dict(bytes=len(actual),sha256=_sha(actual))) not in (prior,inventory[name]):
                raise ValueError('Native fixed file changed outside this transaction: '+name)
            if temporary.exists():
                partial=_partial(temporary,len(data))
                if partial!=data and (state['phase']!='writing-'+name or not data.startswith(partial)):
                    raise ValueError('Preserve a different native staging file: '+name)
        system.mkdir(exist_ok=True)
        for name,data in desired.items():
            guard();path=system/name;temporary=system/(name+'.NEW');guarded_path(path,root);guarded_path(temporary,root)
            if not path.exists() or cache._read(path,0x400000)!=data:
                progress('Preparing Nano native file '+name+'...')
                state['phase']='writing-'+name;_save(journal,state,durable=True)
                if temporary.exists():
                    partial=_partial(temporary,len(data))
                    if not data.startswith(partial):raise ValueError('Native staging bytes changed')
                    with temporary.open('r+b') as writer:
                        writer.seek(len(partial));writer.write(data[len(partial):]);writer.flush();os.fsync(writer.fileno())
                else:
                    with temporary.open('xb') as writer:writer.write(data);writer.flush();os.fsync(writer.fileno())
                guard();guarded_path(path,root);guarded_path(temporary,root)
                if cache._read(temporary,0x400000)!=data:raise OSError('Complete native staging readback differs')
                prior=state['predecessors'][name]
                if path.exists():
                    live=cache._read(path,0x400000)
                    if dict(bytes=len(live),sha256=_sha(live)) not in (prior,inventory[name]):
                        raise ValueError('Native predecessor changed before publication: '+name)
                elif prior is not None:
                    raise ValueError('Native predecessor disappeared before publication: '+name)
                os.replace(temporary,path)
                with path.open('r+b') as writer:os.fsync(writer.fileno())
            guard()
            if cache._read(path,0x400000)!=data:raise OSError('Complete native published file readback differs')
            if name not in state['verified']:state['verified'].append(name)
            state['phase']='verified-'+name;_save(journal,state,durable=True)
        state.update(phase='native-files-published-verified');_save(journal,state,durable=True)
        return state


def handoff_stock(preparation,preflight,receipt,*,progress=lambda message:None):
    """Enter authentic Apple only after a live complete Root-absent preimage.

    The packaged compact helper enters automatically, so it has no interactive
    prepare/jump handshake. A saved inventory alone cannot permit this entry:
    every boot byte is rechecked in the exact selected inspector before upload.
    """
    import zlib
    from tools.link import nano4_recovery
    from tools.link.nano4_monitor import _artifacts,_output,connect,upload
    from tools.link.nano4_boot_backup import _verify_live_block
    from tools.link.apple_dfu import interfaces
    from tools.link.nano4_dfu import _location
    selected=initial.inputs(preparation);proof=_preflight(preflight,selected)
    artifacts=initial._path(preparation).parent/'artifacts'
    payload,code=nano4_recovery._payload(artifacts/'loader/apple')
    if not payload.get('automatic_apple_entry'):
        return nano4_recovery.handoff(artifacts/'inspection',artifacts/'loader/apple',receipt,require_secondary=True)
    report,_=_artifacts(artifacts/'inspection');rows=interfaces(pids=(0x1225,))
    if len(rows)!=1 or _location(rows[0]['path'])!=proof['usb_location']:
        raise ValueError('The inspected Nano USB location changed before Apple handoff')
    if payload['apple_image_sha256']!=_sha(selected['files']['apple/boot.img1']):
        raise ValueError('Apple handoff payload differs from its selected authentic image')
    expected=_expected(selected['files'],proof['geometry']);stride=4096+proof['geometry']['spare_bytes']
    destination=_output(receipt)
    result=dict(format='linnet-n58-apple-handoff-observation-v1',phase='selected',build_id=payload['build_id'],
        payload_sha256=_sha(code),persistent_writes=False,automatic_apple_entry=True,
        apple_usb_detected=False,apple_interface_confirmed=False,standalone_boot_verified=False,
        preflight_sha256=_sha(cache._read(preflight,65536)),automatic_mutation_replay=False)
    _save(destination,result,replace=False,durable=True)
    try:
        device,identity=connect(report['build_id'])
        with device:
            for bank in range(4):
                progress('Checking live boot bank '+str(bank)+' before Apple entry...')
                _verify_live_block(device,bank,expected[bank],stride)
            result.update(phase='complete-Root-absent-preimage-verified',previous_identity=identity,
                live_boot_sha256=[_sha(data) for data in expected],secondary_prefixes_verified=True)
            _save(destination,result,durable=True)
            upload(device,code)
            result['phase']='automatic-Apple-entry-attempted';_save(destination,result,durable=True)
            crc=zlib.crc32(code)
            try:device.control(0x40,0x60,value=crc&0xffff,index=crc>>16)
            except OSError as error:result['entry_ack_uncertain']=str(error)
        return nano4_recovery._observe_apple(payload,proof['usb_location'],result)
    except Exception as error:
        result.update(failed_phase=result['phase'],phase='failed',error_type=type(error).__name__,error=str(error));raise
    finally:_save(destination,result,durable=True)
