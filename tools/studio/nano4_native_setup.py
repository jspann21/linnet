"""Complete and verify a stock Nano installation selected in Media Manager."""
import json
import hashlib
from pathlib import Path
import struct
import time
import zlib

from tools.studio import nano4_native_initial as package,nano4_native_initial_cache as initial
from tools.studio import nano4_setup_cache as cache,nano4_native_stage as staging
from tools.studio import nano4_native_install as publication,nano4_initial_maintenance as maintenance
from tools.studio.installer import _save
from tools.studio.nano4_bringup import _quiet,_same,_telemetry

FORMAT='linnet-n58-native-setup-v1'


def _check_setup_image(selected, state, ready):
    image = prebuilt_json(selected['files']['os/image.json'])
    identity = ready['identity']
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'os' or
            identity.get('build_id') != image['build_id'] or identity.get('image_sha256') != image['sha256'] or
            ready['native_storage'].get('installation_id') != state['installation_id']):
        raise ValueError('The running Nano differs from the selected installation or its OS image')


def _fresh_placement_startup(selected, state, saved, connection, progress):
    """Retire evidence of a terminal job only after a separately recovered boot.

    The old receipt is preserved. A fresh map inspection decides whether any
    new request is needed; an old Prepare or continuation is never repeated.
    """
    from tools.link.campaign import connect,wait_ready
    from tools.link.nano4_link import storage_state
    from tools.link.nano4_relocation import observe
    identity=connection['identity'];old=saved.get('previous_identity',{});before=saved.get('previous_storage',{})
    terminal=saved.get('observation',{});nonce=saved.get('nonce','')
    try:request=struct.pack('<2I',1,old['generation'])+bytes.fromhex(before['root_sha256']+nonce)
    except (KeyError,ValueError,TypeError,struct.error):raise ValueError('The old recovery-file request needs inspection')
    if (saved.get('format')!='linnet-n58-recovery-file-repair-v1' or
            saved.get('automatic_mutation_replay') is not False or saved.get('complete') is not False or
            terminal.get('state')!=5 or not terminal.get('error') or terminal.get('unsafe') is not False or
            terminal.get('nonce')!=nonce or len(nonce)!=64 or nonce in ('0'*64,'f'*64) or
            saved.get('request')!=request.hex() or before.get('installation_id')!=state['installation_id'] or
            identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='os' or
            identity.get('profile')!='release' or not identity.get('healthy') or
            identity.get('generation',0)<=old.get('generation',0)):
        raise ValueError('The saved recovery-file job has no verified terminal restart boundary')
    session,_,actual=connect(port=connection['port'],deadline_seconds=10)
    try:
        if not _same(actual,identity):raise ValueError('The Nano changed before recovery-file inspection')
        native=storage_state(session,identity);live=observe(session,identity)
        if (native['installation_id']!=state['installation_id'] or native['state']!=1 or
                not native['startup_confirmed'] or not native['native_write_candidate_ready'] or
                native['attempt_pending'] or native['root_masks']!=0x707 or native['error'] or
                native['boot_generation']<=before['boot_generation'] or
                native['recovery_sha256']!=before['recovery_sha256'] or
                live['state'] or live['unsafe'] or live['error']):
            raise ValueError('The Nano has no fresh idle recovery-file inspection boundary')
    finally:session.close()
    expected=dict(identity,sha256=identity['image_sha256'])
    ready=wait_ready(port=connection['port'],expected=expected,generation=identity['generation'],library=True,timeout=180)
    if ready['native_storage']['installation_id']!=state['installation_id']:
        raise ValueError('The Nano installation changed during fresh readiness checks')
    _check_setup_image(selected,state,ready)
    progress('The previous recovery-file job stopped before this verified startup. Checking placement with a new receipt…')
    return ready


def _complete_ready(selected, state, save, root, ready, progress):
    """Complete setup only after the installed OS has a usable recovery map."""
    _check_setup_image(selected,state,ready)
    def library_unchanged(value):
        if any(value['library'][key] != state['baseline']['library'][key]
               for key in ('tracks','library_sha256')):
            raise RuntimeError('The original media library differs after native installation')
    library_unchanged(ready)
    from tools.studio.nano4_native_update import RELOCATION_FEATURE
    features = selected['files']['os/OS0.LOS'].count(RELOCATION_FEATURE)
    if features > 1:
        raise ValueError('The native installation has ambiguous recovery-file repair support')
    if features:
        from tools.studio.nano4_native_relocation import repair, resume, verify_complete
        from tools.studio.nano4_native_remove import _native
        transaction = Path(state.get('recovery_file_transaction',root/'recovery-file-repair.json'))
        if transaction.parent.resolve()!=root.resolve() or transaction.suffix!='.json':
            raise ValueError('The recovery-file receipt is outside this setup')
        save('recovery-file-preparation-attempted', ready=ready,
             recovery_file_transaction=str(transaction), installation_complete=False)
        if transaction.exists():
            # A retained child is observed against its exact saved nonce. A
            # completed child is independently checked; no Prepare is replayed.
            saved = prebuilt_json(cache._read(transaction,1024*1024))
            # An accepted relocation freezes ordinary media access until its
            # verified restart. General discovery deliberately requires media
            # readiness, so reconnect to the child's exact saved endpoint.
            # resume/verify_complete independently check the live identity,
            # installation, retained nonce and Root before any next action.
            from tools.link.campaign import connect
            connection = dict(saved['connection'])
            if connection.get('native_installation_id') != state['installation_id']:
                raise ValueError('The saved recovery-file job belongs to another Nano installation')
            session, _, identity = connect(port=connection['port'],deadline_seconds=10)
            try:
                connection['identity'] = identity
            finally:
                session.close()
            if (not _same(saved.get('previous_identity',{}),identity) and not saved.get('complete') and
                    saved.get('observation',{}).get('state')==5):
                ready=_fresh_placement_startup(selected,state,saved,connection,progress)
                library_unchanged(ready)
                previous=str(transaction)
                transaction=root/('recovery-file-repair-'+str(identity['generation'])+'.json')
                if transaction.exists():raise ValueError('The later recovery-file receipt already exists; inspect it before continuing')
                state.setdefault('retired_recovery_file_attempts',[]).append(previous)
                save('recovery-file-preparation-attempted',ready=ready,
                     recovery_file_transaction=str(transaction),installation_complete=False)
                result=repair(connection,transaction,progress=progress)
            else:
                result = (verify_complete if saved.get('complete') else resume)(connection,transaction,progress=progress)
        else:
            connection = _native(state['installation_id'],False,progress)
            if not _same(connection['identity'],ready['identity']):
                raise ValueError('The installed Nano changed before recovery-file preparation')
            result = repair(connection,transaction,progress=progress)
        if not result.get('passed'):
            raise RuntimeError('The native recovery file is not ready for Apple startup')
        ready = result.get('ready',ready)
        library_unchanged(ready)
        state['recovery_file_repair'] = result
    save('native-startup-confirmed',installation_complete=True,ready=ready,
         summary='Native Nano installation and persistent startup verified. The media library is preserved.')
    return state


def _selection(preparation):
    preparation=initial._path(preparation);selected=initial.inputs(preparation)
    if not (package.MAINTENANCE_FILES|package.PREVIOUS_FILES)<=set(selected['files']):
        raise ValueError('Select the complete native installation package with both maintenance roles')
    return preparation,selected


def _saved(path):
    path=Path(path);cache._guard(path)
    if path.name!='native-setup.json':raise ValueError('Select the saved native Nano setup')
    state=prebuilt_json(cache._read(path,65536))
    if (state.get('format')!=FORMAT or state.get('origin')!='apple' or state.get('ordinary_installation') is not False or
            state.get('automatic_mutation_replay') is not False or
            type(state.get('root_publication_attempted')) is not bool or
            state.get('full_bringup_complete') is not False):raise ValueError('Invalid saved native Nano setup')
    return state


def prebuilt_json(data):
    from tools.studio.nano4_prebuilt import _json
    return _json(data)


def _wait_dfu(state,save,progress,instruction,cancelled):
    from tools.link.apple_dfu import interfaces,AppleDFU
    from tools.link.nano4_dfu import _location
    from tools.studio.nano4_setup import Cancelled
    save('waiting-dfu')
    message='Turn Hold off. Hold Menu + Select through the restart until Media Manager tells you to release. Keep USB connected.'
    progress(message);instruction(dict(message=message,action='hold',can_stop=True))
    # This is a user-controlled physical gate, with no open media writer.
    # Keep each USB query bounded and cancellation available; the time a user
    # takes to reach the device is not an installation failure.
    while True:
        if cancelled():save('stopped-before-dfu');raise Cancelled('Native Nano setup saved before DFU. Resume it from iPod setup.')
        rows=interfaces(pids=(0x1225,))
        if len(rows)>1:raise ValueError('Connect exactly one Nano during native setup')
        if rows and _location(rows[0]['path'])==state['usb_location']:
            # Native OS/recovery share PID1225 with BootROM. Location and PID
            # alone cannot establish a DFU transition from a live kernel.
            try:
                with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
                    descriptor=device.control(0x80,6,value=0x100,length=18,timeout_ms=1000)
                    bootrom=(len(descriptor)==18 and descriptor[8:12]==bytes.fromhex('ac052512') and
                        descriptor[16]!=0 and device.state()==2)
            except OSError:bootrom=False
            except ValueError as error:
                if str(error)!='Select a currently enumerated Apple DFU interface':raise
                # Windows can retire this enumerated interface before open.
                # Retry discovery only; no upload or device command was sent.
                bootrom=False
            if bootrom:break
        time.sleep(.2)
    message='Release Menu + Select now. Media Manager is checking the native Nano build.'
    progress(message);instruction(dict(message=message,action='release',can_stop=True));time.sleep(2)
    instruction(dict(message='Nano detected. Checking installation files and storage. Keep USB connected.',can_stop=True))


def _ready_proposal(preparation,role,usb_bytes,output,progress):
    from tools.link.apple_dfu import interfaces,AppleDFU
    from tools.link.nano4_initial_root import begin,wait_ready
    selected=initial.inputs(preparation)
    initial.launch_preparation(preparation,role,output)
    rows=interfaces(pids=(0x1225,))
    if len(rows)!=1:raise ValueError('Expected one executing native preparation image')
    observed={'time':0.0,'label':None};started=time.monotonic()
    def preparing(state):
        phase=state['phase']
        label=('Waiting for Nano storage' if phase==1 else 'Verifying the recovery image' if phase in (2,3,4,5) else
            'Verifying the native OS file' if phase in (12,13,14,15,16) else 'Checking native NAND ownership' if phase==6 else
            'Checking boot bank '+str(state['bank']+1)+' of 4' if phase==7 else
            'Checking Recovery placement through read-only FAT' if phase in (17,18) else
            'Independently verifying physical Recovery pages' if phase in (19,20,21) else
            'Checking setup files' if phase in (22,23,24,25) else
            'Checking storage for installation' if phase in (26,27,28) else 'Validating the native Root proposal')
        now=time.monotonic()
        if label!=observed['label'] or now-observed['time']>=2:
            details=_save_preparation_status(device,output,state)
            plan=details.get('relocation_plan',{})
            message=label+'...'
            if phase==1:
                mapper=details.get('storage',{}).get('audit',{}).get('mapper',{})
                storage_label={1:'Checking Apple storage mappings',2:'Checking Apple storage mappings',
                    7:'Reading storage control records',8:'Reconstructing storage ownership',
                    9:'Reconciling storage ownership',10:'Finding factory storage records',
                    11:'Verifying free storage',12:'Checking factory storage records',
                    13:'Checking initial installation records'}.get(mapper.get('phase'),'Mounting Nano storage')
                factory=details.get('storage',{}).get('audit',{}).get('factory',[])
                if factory:
                    chip=next((i+1 for i,v in enumerate(factory) if v['phase']==1),4)
                    storage_label+=f': chip {chip} of 4, {sum(v["reads"] for v in factory):,} pages checked'
                message=storage_label+'...'
            elif phase in (22,23,24,25) and plan:
                percent=(100*plan['file_offset']//plan['file_bytes'] if phase in (24,25) and plan['file_bytes'] else 0)
                message=f"Checking setup file {min(9,plan['file_index']+1)} of 9 ({percent}%)..."
            elif phase in (26,27,28) and plan:
                message=f"Checking storage: step {min(4,max(1,plan['plan_phase']))} of 4..."
            message+=f' ({int(now-started)} s)'
            progress(message)
            observed['detail']=message
            observed.update(time=now,label=label)
    with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
        begin(device,usb_bytes)
        result=wait_ready(device,publication._binding(selected['files']),selected['files']['os/OS0.LOS'],progress=preparing)
    _save(Path(output).with_suffix('.preparation.json'),result['state'],durable=True)
    _assess_proposal(selected,result,output,allow_commission=role in ('inspect','commission'))
    return result


def _commission_candidate(selected,result):
    # This only chooses the deeper native examination. It is never storage
    # admission, a physical plan, or permission to publish the initial Root.
    from tools.studio.nano4_initial_quarantine import extract,decode,admission_mode
    files=selected['files'];image=files['loader/recovery/RECOVERY.LOS']
    if not package.COMMISSION_FILES<=set(files) or admission_mode(image)!='verified-remap-only':return False
    record=extract(image)
    if record is None:return False
    candidate=decode(record);v=result.get('quarantine_observation',{})
    owner=v.get('virtual_owner')
    return (v.get('state')=='classified' and v.get('write_authority') is False and
        v.get('candidate_sha256')==candidate['sha256'] and
        v.get('admission_sha256')==hashlib.sha256(result['evidence']).hexdigest() and
        (v.get('ce'),v.get('virtual_block'),v.get('historical_physical_block'),v.get('current_physical_block'),
         v.get('historical_physical_virtual_owner'))==
        (candidate['ce'],candidate['virtual_block'],candidate['physical_block'],candidate['physical_block'],candidate['virtual_block']) and
        isinstance(owner,dict) and owner==v.get('historical_physical_owner') and
        owner.get('role')=='base' and type(owner.get('logical')) is int and owner.get('winning_pages')==0 and
        owner.get('log_index') is None and
        all(v.get(key) is True for key in ('virtual_base_closed','historical_base_closed')) and
        all(v.get(key) is False for key in ('virtual_remapped','current_factory_excluded','current_spare','current_ring',
            'historical_factory_excluded','historical_spare','historical_ring')))


def _assess_proposal(selected,result,output,*,allow_commission=False):
    # Retain the read-only diagnosis before the existing compatibility gate.
    if 'quarantine_observation' in result:
        # Preserve the complete independently read proposal before refusal.
        # Repeating observation may confirm the same bytes, never replace them.
        evidence_files=[('.root.bin',result['root']),('.evidence.bin',result['evidence']),
            ('.boot-hashes.bin',result['physical_hashes']),
            ('.quarantine.bin',result['quarantine_observation_wire']),
            *((f'.member-{n}.bin',frame) for n,frame in enumerate(result['frames']))]
        if 'provisional_recovery' in result:
            evidence_files.extend([('.recovery-placement.bin',result['provisional_recovery_wire']),
                ('.recovery-map.bin',result['provisional_recovery_map'])])
        if 'initial_relocation' in result:
            evidence_files.extend([('.relocation-plan.bin',result['initial_relocation_frame']),
                ('.relocation-successor.bin',result['initial_relocation_successor']),
                ('.relocation-files.bin',result['initial_relocation_files'])])
        for suffix,data in evidence_files:
            cache._write_exact(Path(output).with_suffix(suffix),data)
        _save(Path(output).with_suffix('.proposal.json'),
            dict(state=result['state'],proof=result['proof'],
                 files={Path(output).with_suffix(suffix).name:hashlib.sha256(data).hexdigest()
                        for suffix,data in evidence_files}),durable=True)
        _save(Path(output).with_suffix('.quarantine.json'),result['quarantine_observation'],durable=True)
        if 'provisional_recovery' in result:
            _save(Path(output).with_suffix('.recovery-placement.json'),result['provisional_recovery'],durable=True)
        if 'initial_relocation' in result:
            _save(Path(output).with_suffix('.relocation-plan.json'),result['initial_relocation'],durable=True)
        if result['quarantine_observation']['state']=='unknown':
            raise RuntimeError('The Nano could not verify storage ownership for installation. '
                'Setup stopped before publishing startup. The diagnostics are saved; keep USB connected.')
    from tools.studio.nano4_initial_quarantine import initial_control_check
    admission=initial_control_check(selected['files']['loader/recovery/RECOVERY.LOS'],result['evidence'],
        result.get('quarantine_observation'),root=result['root'])
    if admission is not None:
        _save(Path(output).with_suffix('.admission.json'),admission,durable=True)
        if not admission['compatible']:
            if allow_commission and _commission_candidate(selected,result):
                result['requires_commissioning']=True
                return
            raise RuntimeError('This Nano recovery build cannot install Linnet with the current Apple storage layout. '
                'Setup stopped before publishing startup. The saved files and diagnostics are retained.')


def _save_preparation_status(device,output,state):
    evidence=dict(state)
    if state.get('reserved')==3:
        from tools.studio.nano4_initial_relocation import progress as plan_progress
        evidence['relocation_plan']=plan_progress(device.control(0xc0,0xc4,index=12,length=64))
    if state['phase']==1:
        from tools.link.nano4_initial_root import storage_snapshot,storage_audit_snapshot
        evidence['storage']=storage_snapshot(device)
        evidence['storage']['audit']=storage_audit_snapshot(device)
    _save(Path(output).with_suffix('.preparation.json'),evidence,durable=True)
    storage=evidence.get('storage',{})
    if storage.get('phase')==9 or storage.get('quarantined'):
        raise RuntimeError('Nano storage could not mount for installation '
            f'(storage error {storage.get("error",0)}). The diagnostic state has been saved; '
            'startup records have not been published.')
    return evidence


def _commission_files(state,root,proposal):
    staged=prebuilt_json(cache._read(root/'file-publication/files.json',65536))
    inventory=proposal.get('initial_relocation',{}).get('files',{})
    if (staged.get('phase')!='native-files-published-verified' or
            staged.get('package_sha256')!=state['package_sha256'] or
            staged.get('installation_id')!=state['installation_id'] or len(inventory)!=9 or
            any(inventory.get(name)!=value for name,value in staged.get('files',{}).items())):
        raise ValueError('Native storage repair files differ from verified Apple staging')
    if 'LIBRARY.PDB' not in staged['files'] and (
            inventory['LIBRARY.PDB']['sha256']!=state['baseline'].get('library_file_sha256')):
        raise ValueError('The native library changed before storage repair')


def _commission(preparation,state,save,root,progress,*,continuing=False):
    """Own one native request. Resume observes it and never resubmits it."""
    from tools.link.apple_dfu import interfaces,AppleDFU
    from tools.link import nano4_native_os,nano4_initial_commission as operation
    from tools.link.nano4_dfu import _location
    from tools.link.nano4_initial_root import read_ready
    preparation,selected=_selection(preparation)
    inspection=preparation.parent/'artifacts/inspection';output=root/'native-commission.json'
    if continuing:
        # A live exact executable is mandatory. A saved completion, cold intent,
        # changed device, or missing ACK cannot authorize a new native lifetime.
        report,payload,extent=initial._execution(selected['files'],'commission')
        nano4_native_os.observe(report,payload,extent,expected_location=state['usb_location'])
        rows=interfaces(pids=(0x1225,))
        if len(rows)!=1 or _location(rows[0]['path'])!=state['usb_location']:
            raise ValueError('The accepted Nano storage repair connection has changed')
        with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
            proposal=read_ready(device,publication._binding(selected['files']),selected['files']['os/OS0.LOS'])
        _assess_proposal(selected,proposal,output,allow_commission=True)
        if proposal['proof']!=state.get('commissioning_proof'):
            raise ValueError('The accepted native storage repair proposal has changed')
    else:
        save('launching-native-commission')
        progress('Checking storage and every setup file before repair...')
        proposal=_ready_proposal(preparation,'commission',state['usb_logical_bytes'],output,progress)
    if not proposal.get('requires_commissioning') or proposal['state']['reserved']!=3:
        raise ValueError('The fixed native storage repair requires its complete original layout examination')
    _commission_files(state,root,proposal)
    rows=interfaces(pids=(0x1225,))
    if len(rows)!=1 or _location(rows[0]['path'])!=state['usb_location']:
        raise ValueError('Expected the same Nano before native storage repair')
    observed={'time':0.0,'label':None};started=time.monotonic()
    labels={1:'Preserving Apple recovery',2:'Checking the inactive storage record',3:'Checking the unused storage block',
        4:'Preparing the unused storage block',5:'Preparing the inactive storage record',6:'Copying and verifying storage',
        7:'Rechecking storage ownership',8:'Rechecking the retained storage record',9:'Rechecking selected storage records',
        10:'Rechecking Apple recovery',11:'Publishing and verifying storage mapping',12:'Rediscovering repaired storage',
        13:'Checking repaired storage ownership',14:'Checking the new storage records',15:'Verifying the preserved storage copy',
        16:'Verifying logical media',17:'Checking recovery file placement',18:'Verifying recovery pages',
        19:'Opening the repaired filesystem',20:'Opening setup files',21:'Verifying setup files',
        22:'Checking all Apple recovery copies',23:'Restoring Apple recovery copies',24:'Storage repair verified'}
    def status(value):
        now=time.monotonic();label=labels.get(value['phase'],'Starting native storage repair')
        if label!=observed['label'] or now-observed['time']>=2 or value['error']:
            _save(output.with_suffix('.progress.json'),dict(value,elapsed_seconds=round(now-started,1)),durable=True)
            progress(f'{label}... ({int(now-started)} s)')
            observed.update(time=now,label=label)
    with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
        if not continuing:
            # Persist before SETUP. A lost ACK remains an attempted request;
            # the only permitted follow-up is observation of this exact role.
            save('native-commission-attempted',commissioning_attempted=True,commissioning_proof=proposal['proof'])
            operation.begin(device,proposal)
        result=operation.wait_complete(device,proposal,progress=status)
    _save(output.with_suffix('.complete.json'),result,durable=True)
    save('native-commission-verified',commissioning_complete=True)
    nano4_native_os.return_to_monitor(inspection,initial.observation_report(preparation,'commission'),root/'native-commission-return.json')
    save('native-commission-returned',commissioning_returned=True)


def _finish(preparation,state,save,root,progress,instruction,cancelled,*,inspection_running=False,prepared_inspection=None,after_commission=False):
    from tools.link import nano4_native_os,nano4_boot_install
    from tools.link.apple_dfu import interfaces,AppleDFU
    from tools.studio.nano4_setup import Cancelled
    preparation,selected=_selection(preparation);artifacts=preparation.parent/'artifacts';inspection=artifacts/'inspection'
    inspection_output=root/('native-post-commission.json' if after_commission else 'native-inspection.json')
    if prepared_inspection is None:
        if not inspection_running:
            _wait_dfu(state,save,progress,instruction,cancelled)
            save('launching-native-inspection');initial.launch_inspection(preparation,root/'inspection-dfu.json')
        else:save('launching-native-inspection')
        progress('Checking the complete native image and live Nano storage...')
        proposal=_ready_proposal(preparation,'inspect',state['usb_logical_bytes'],inspection_output,progress)
    else:proposal=prepared_inspection
    save('native-inspection-verified',inspection_proof=proposal['proof'])
    if after_commission and proposal.get('requires_commissioning'):
        raise RuntimeError('Native storage repair did not produce the required installation layout')
    nano4_native_os.return_to_monitor(inspection,initial.observation_report(preparation,'inspect'),inspection_output.with_name(inspection_output.stem+'-return.json'))
    if cancelled():raise Cancelled('Native inspection finished before Root publication. Keep the saved setup receipts.')
    if proposal.get('requires_commissioning'):
        instruction(dict(message='Preparing and verifying Nano storage. Keep USB connected.',can_stop=False))
        _commission(preparation,state,save,root,progress)
        # Fresh admission after a real new mapper lifetime. The old Root and
        # ADM describe the original mapping and must never be published here.
        return _finish(preparation,state,save,root,progress,instruction,cancelled,
            inspection_running=True,after_commission=True)
    progress('Preparing native recovery metadata. Keep USB connected.')
    instruction(dict(message='Preparing native recovery and startup. Keep USB connected.',can_stop=False))
    save('launching-native-initializer')
    initialized=_ready_proposal(preparation,'initialize',state['usb_logical_bytes'],root/'native-initializer.json',progress)
    if (initialized['root']!=proposal['root'] or initialized['frames']!=proposal['frames'] or
            initialized['evidence']!=proposal['evidence'] or initialized['physical_hashes']!=proposal['physical_hashes'] or
            initialized.get('quarantine_observation_wire')!=proposal.get('quarantine_observation_wire') or
            initialized.get('provisional_recovery_wire')!=proposal.get('provisional_recovery_wire') or
            initialized.get('provisional_recovery_map')!=proposal.get('provisional_recovery_map')):
        raise ValueError('The native initial proposal changed after read-only inspection')
    rows=interfaces(pids=(0x1225,))
    if len(rows)!=1:raise ValueError('Expected one native initializer before publication')
    # This boundary precedes the separately journaled one-shot publication. A
    # failed receipt/ACK must be inspected, never restart the initial installer.
    save('publishing-native-Root',root_publication_attempted=True)
    with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
        published=publication.publish_ready(device,preparation,output=root/'initial-publication')
    save('native-Root-verified',publication=published['transaction'])
    payload=maintenance.from_publication(preparation,published['transaction'],root/'bound-primary-maintenance')
    nano4_native_os.return_to_monitor(inspection,initial.observation_report(preparation,'initialize'),root/'native-initializer-return.json')
    return _install_published_primary(preparation,state,save,root,progress,payload=payload)


def _install_published_primary(preparation,state,save,root,progress,*,payload=None):
    from tools.link import nano4_boot_install
    preparation,selected=_selection(preparation)
    artifacts=preparation.parent/'artifacts';inspection=artifacts/'inspection'
    if state.get('primary_transaction') or (root/'primary-install').exists():
        raise ValueError('Primary installation already has a transaction; inspect it without replay')
    if Path(state['publication'])!=root/'initial-publication/publication.json':
        raise ValueError('Published Root belongs to a different setup')
    if payload is None:
        payload=maintenance.from_publication(preparation,state['publication'],root/'bound-primary-maintenance')
    progress('Installing the native startup image and verifying every boot page...')
    save('preparing-primary-installation')
    folder,plan=nano4_boot_install.prepare_guarded_initial(inspection,payload,artifacts/'stage',artifacts/'loader',
        artifacts/'previous',artifacts/'apple/boot.img1',root/'initial-publication/root.bin',root/'primary-install')
    save('primary-installation-attempted',primary_transaction=str(folder/'transaction.json'))
    nano4_boot_install.activate(folder,plan,payload);nano4_boot_install.apply(folder,plan)
    save('primary-installation-verified')
    nano4_boot_install.restart_guarded_initial(folder,plan,state['port'],progress=progress)
    ready=plan['native_startup']
    return _complete_ready(selected,state,save,root,ready,progress)



def _stage_and_finish(preparation,state,save,root,progress,instruction,cancelled):
    from tools.studio import nano4_setup
    from tools.content.media_volume import refresh
    from tools.link.eject import eject
    if cancelled():raise nano4_setup.Cancelled('Stopped before Apple file staging')
    proof_path=state['preflight']
    save('entering-Apple-mode');progress('Opening Apple mode to prepare the native Nano files...')
    staging.handoff_stock(preparation,proof_path,root/'Apple-handoff.json',progress=progress)
    return _stage_apple_files(preparation,state,save,root,progress,instruction,cancelled)


def _stage_apple_files(preparation,state,save,root,progress,instruction,cancelled):
    """Revalidate exact staged files before a safe eject; never replay NAND."""
    from tools.studio import nano4_setup
    from tools.content.media_volume import refresh
    from tools.link.eject import eject
    if cancelled():raise nano4_setup.Cancelled('Stopped before rechecking Apple file staging')
    proof_path=state['preflight']
    save('staging-native-files')
    identity=nano4_setup._wait_apple_media(state['usb_location'])
    if state.get('origin')=='apple':
        from tools.studio.nano4_stock import check_library,empty_library
        baseline=dict(state['baseline'])
        files_path=root/'file-publication/files.json'
        if not baseline['library_present'] and files_path.exists():
            staged=prebuilt_json(cache._read(files_path,65536))
            catalogue=empty_library()
            if (staged.get('installation_id')==state['installation_id'] and
                    staged.get('package_sha256')==state['package_sha256'] and
                    staged.get('predecessors',{}).get('LIBRARY.PDB','missing') is None and
                    staged.get('files',{}).get('LIBRARY.PDB')==dict(bytes=len(catalogue),sha256=package._sha(catalogue)) and
                    baseline['library_file_sha256']==package._sha(catalogue) and
                    (Path(identity['root'])/'.LINNET/LIBRARY.PDB').exists()):
                baseline['library_present']=True
        check_library(identity,baseline)
    save('staging-native-files',usb_logical_bytes=identity['sector_bytes'])
    staged=staging.stage(preparation,identity,proof_path,root/'file-publication',progress=progress)
    if staged['phase']!='native-files-published-verified':raise RuntimeError('Native files have not been completely verified')
    identity=refresh(identity);save('ejecting-staged-files')
    progress('Safely ejecting the verified Nano files...')
    state['eject']=eject(identity['disk_number'],identity['disk_serial'])
    if not state['eject'].get('ejected'):raise RuntimeError('Windows did not safely eject the Nano; inspect the saved file staging')
    save('native-files-verified',files_verified=True)
    return _finish(preparation,state,save,root,progress,instruction,cancelled)

def _recover_inspection(preparation,root,progress,*,after_commission=False):
    """Recognize only the inspection image belonging to this stock setup."""
    from tools.link.nano4_monitor import connect, _artifacts
    preparation,selected=_selection(preparation);inspection=preparation.parent/'artifacts/inspection'
    output=root/('native-post-commission.json' if after_commission else 'native-inspection.json')
    expected,_=_artifacts(inspection)
    try:
        device,_=connect(expected['build_id']);device.close();return
    except (OSError,RuntimeError):pass
    from tools.link.apple_dfu import interfaces,AppleDFU
    from tools.link import nano4_native_os
    rows=interfaces(pids=(0x1225,));native=None;certificate=None
    if len(rows)==1:
        with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
            descriptor=device.control(0x80,6,value=0x100,length=18)
            if len(descriptor)==18 and descriptor[8:14]==bytes.fromhex('ac0525120113') and not descriptor[16]:
                native=device.control(0xc0,0xa0,length=64)
                certificate=device.control(0xc0,0xaa,length=64)
    if native is not None:
        metadata,payload,extent=initial._execution(selected['files'],'inspect')
        words=struct.unpack_from('<14I',certificate,8) if len(certificate)==64 else ()
        source_code=selected['files']['inspection/monitor.bin']
        if (len(native)==64 and native[:8]==b'LNN4OS01' and native[8:40].hex()==metadata['build_id'] and
                words[:5]==(0x31524e4c,0x22000050,len(source_code),zlib.crc32(source_code),zlib.crc32(source_code)) and
                words[5:7]==(0,0) and not words[13]):
            from tools.link.nano4_initial_root import wait_ready
            with AppleDFU(rows[0]['path'],pids=(0x1225,)) as device:
                actual=b''.join(nano4_native_os._read(device,0xa3,at,min(64,extent-at)) for at in range(0,extent,64))
                if actual!=payload[:extent]:raise ValueError('Complete continuing inspection code differs from the selected package')
                progress('Continuing the existing read-only Nano storage examination...')
                observed={'time':0.0,'key':None}
                def status(value):
                    now=time.monotonic();key=(value['phase'],value['bank'])
                    if now-observed['time']>=2 or key!=observed['key']:
                        _save_preparation_status(device,output,value)
                        if key!=observed['key']:
                            progress('Waiting for native storage...' if value['phase']==1 else
                                'Checking boot bank '+str(value['bank']+1)+' of 4...' if value['phase']==7 else
                                'Verifying native preparation files and ownership...')
                        observed.update(time=now,key=key)
                result=wait_ready(device,publication._binding(selected['files']),selected['files']['os/OS0.LOS'],progress=status)
                _save(output.with_suffix('.preparation.json'),result['state'],durable=True)
                _assess_proposal(selected,result,output,allow_commission=not after_commission)
                return result
    raise RuntimeError('The uncertain RAM launch needs inspection; no validated live recovery monitor was found')


def _resume_kind(path,state):
    if state.get('installation_complete'):return None
    if state['root_publication_attempted']:
        phase=state.get('phase');failed=state.get('failed_phase')
        if (not state.get('primary_transaction') and not (path.parent/'primary-install').exists() and
                (phase=='native-Root-verified' or phase=='inspection-required' and failed in
                    ('native-Root-verified','waiting-primary-inspector','primary-inspector-verified') or
                 state.get('primary_monitor_recovery') is True and phase in
                    ('waiting-primary-inspector','waiting-dfu','stopped-before-dfu','primary-inspector-verified'))):
            child=path.parent/'initial-publication/publication.json'
            if Path(state.get('publication',''))!=child:return None
            try:published=prebuilt_json(cache._read(child,65536))
            except (OSError,ValueError):return None
            if (published.get('format')==publication.FORMAT and published.get('phase')=='publication-verified' and
                    published.get('publication_complete') is True and published.get('installation_complete') is False and
                    published.get('installation_id')==state['installation_id'] and
                    published.get('package_sha256')==state['package_sha256']):return 'primary-entry'
            return None
        if (state.get('phase')=='recovery-file-preparation-attempted' or
                state.get('phase')=='inspection-required' and
                state.get('failed_phase')=='recovery-file-preparation-attempted'):
            child=Path(state.get('recovery_file_transaction',path.parent/'recovery-file-repair.json'))
            if child.parent.resolve()!=path.parent.resolve() or child.suffix!='.json':return None
            if not child.exists():return 'placement'
            try:
                saved=prebuilt_json(cache._read(child,1024*1024))
            except (OSError,ValueError):return None
            if (saved.get('format')=='linnet-n58-recovery-file-repair-v1' and
                    saved.get('automatic_mutation_replay') is False and
                    (saved.get('phase')=='complete' and saved.get('complete') is True or
                     saved.get('complete') is False and isinstance(saved.get('request'),str) and
                     len(saved['request'])==144 and isinstance(saved.get('nonce'),str) and
                     len(saved['nonce'])==64)):return 'placement'
            return None
        if (state.get('files_verified') and state.get('primary_transaction') and
                (state.get('phase') in ('primary-installation-verified','observing-initial-native-startup') or
                 state.get('phase')=='inspection-required' and state.get('failed_phase') in
                    ('primary-installation-verified','observing-initial-native-startup'))):return 'startup'
        return None
    phase=state.get('phase');failed=state.get('failed_phase')
    if (not state.get('files_verified') and state.get('preflight') and
            (phase in ('staging-native-files','ejecting-staged-files') or
             phase=='inspection-required' and (failed in ('staging-native-files','ejecting-staged-files') or
                failed=='inspection-required' and any(item.get('phase') in ('staging-native-files','ejecting-staged-files')
                    for item in state.get('host_failures',[]) if isinstance(item,dict))))):
        try:
            staged=prebuilt_json(cache._read(path.parent/'file-publication/files.json',65536))
        except (OSError,ValueError):return None
        if (staged.get('phase')=='native-files-published-verified' and
                staged.get('installation_id')==state['installation_id'] and
                staged.get('package_sha256')==state['package_sha256']):return 'staged-files'
        return None
    if state.get('commissioning_attempted'):
        if (phase in ('native-commission-attempted','native-commission-verified') or
                phase=='inspection-required' and failed in ('native-commission-attempted','native-commission-verified')):
            # Never return a kind that launches another native commissioning
            # lifetime. The existing one must still authenticate and be read.
            if not (path.parent/'native-commission-return.json').exists():return 'commission'
            return None
        if state.get('commissioning_returned') and phase=='native-commission-returned':return 'post-commission'
    if (state.get('origin')=='apple' and not state.get('files_verified') and
            (phase=='stock-backup-attempted' or phase=='inspection-required' and failed=='stock-backup-attempted') and
            (path.parent/'stock-inspection.json').is_file()):
        from tools.studio.nano4_stock import readonly_backup_preflight
        if readonly_backup_preflight(path.parent):return 'stock-inspection'
    if (state.get('origin')=='apple' and not state.get('files_verified') and
            (phase in ('launching-stock-inspection','observing-stock-inspection') or phase=='inspection-required' and
             failed in ('launching-stock-inspection','observing-stock-inspection')) and
            (path.parent/'stock-inspection.json').is_file() and
            not (path.parent/'stock-Apple-backup').exists()):return 'stock-inspection'
    if (state.get('origin')=='apple' and not state.get('files_verified') and
            (phase in ('waiting-dfu','stopped-before-dfu') or phase=='inspection-required' and failed in ('waiting-dfu','stopped-before-dfu')) and
            not (path.parent/'stock-inspection.json').exists()):return 'stock-dfu'
    if phase not in ('waiting-dfu','stopped-before-dfu','inspection-required'):return None
    if state.get('files_verified'):
        if phase in ('waiting-dfu','stopped-before-dfu') or failed in ('waiting-dfu','stopped-before-dfu'):return 'dfu'
        if failed in ('launching-native-inspection','inspection-required') and (path.parent/'inspection-dfu.json').is_file():return 'inspection'
    elif phase=='inspection-required' and failed=='entering-Apple-mode' and state.get('preflight') and not (path.parent/'Apple-handoff.json').exists():
        return 'before-entry'
    return None

def resume(transaction,*,progress=lambda message:None,instruction=lambda event:None,cancelled=lambda:False):
    from tools.content.publish import _exclusive as volume_lock
    package.require_stock_install()
    path=Path(transaction);state=_saved(path);preparation,selected=_selection(state['preparation'])
    if not selected.get('apple_predecessor'):
        raise ValueError('Saved Nano predecessor differs from its immutable preparation')
    kind=_resume_kind(path,state);before_entry=kind=='before-entry';recover_ram=kind=='inspection'
    if (kind is None or state.get('package_sha256')!=selected['ready']['package_sha256'] or
            state.get('installation_id')!=selected['ready']['installation_id']):
        raise ValueError('This native setup needs inspection; uncertain Root/primary mutations cannot be replayed')
    root=Path(initial.transaction_directory(preparation))
    if path!=root/'native-setup.json':raise ValueError('Native setup transaction belongs to another preparation')
    # All published image bytes are pinned by the saved Apple file transaction;
    # fresh native initialization rechecks them, current FTL and all boot blocks.
    files=prebuilt_json(cache._read(root/'file-publication/files.json',65536)) if not before_entry and kind not in ('stock-dfu','stock-inspection') else None
    if files is not None and (files.get('phase')!='native-files-published-verified' or files.get('package_sha256')!=state['package_sha256'] or
            files.get('installation_id')!=state['installation_id']):raise ValueError('Saved native file publication is incomplete')
    def save(phase,**values):state.update(phase=phase,**values);_save(path,state,durable=True)
    if state.get('error'):
        state.setdefault('host_failures',[]).append(dict(phase=state.pop('failed_phase',None),error_type=state.pop('error_type',None),error=state.pop('error')))
    with volume_lock(dict(volume_unique_id='linnet-nano4-native-setup')),cache._exclusive(root):
        try:
            if kind in ('stock-dfu','stock-inspection'):
                from tools.studio.nano4_stock import continue_prepared
                return continue_prepared(preparation,state,save,root,progress,instruction,cancelled,
                    inspection_running=kind=='stock-inspection')
            if kind=='staged-files':
                return _stage_apple_files(preparation,state,save,root,progress,instruction,cancelled)
            if kind=='primary-entry':
                return _resume_published_primary(preparation,state,save,root,progress,instruction,cancelled)
            if kind=='placement':
                return _complete_ready(selected,state,save,root,state['ready'],progress)
            if kind=='startup':
                from tools.link.nano4_boot_install import observe_guarded_initial_startup
                transaction=Path(state['primary_transaction'])
                if transaction.name!='transaction.json' or transaction.parent.parent!=root:
                    raise ValueError('Initial primary transaction is outside this saved setup')
                plan=prebuilt_json(cache._read(transaction,1024*1024))
                image=prebuilt_json(selected['files']['os/image.json'])
                if (plan.get('installation_id')!=state['installation_id'] or
                        plan.get('initial_os',{}).get('sha256')!=image['sha256'] or
                        plan['initial_os'].get('build_id')!=image['build_id']):
                    raise ValueError('Initial startup observation belongs to a different installation or OS')
                save('observing-initial-native-startup')
                observe_guarded_initial_startup(transaction.parent,plan,state['port'],progress=progress,cancelled=cancelled,usb_location=state['usb_location'])
                ready=plan['native_startup']
                return _complete_ready(selected,state,save,root,ready,progress)
            if kind=='commission':
                instruction(dict(message='Observing the accepted Nano storage repair. Keep USB connected.',can_stop=False))
                _commission(preparation,state,save,root,progress,continuing=True)
                return _finish(preparation,state,save,root,progress,instruction,cancelled,
                    inspection_running=True,after_commission=True)
            if kind=='post-commission':
                _recover_inspection(preparation,root,progress,after_commission=True)
                return _finish(preparation,state,save,root,progress,instruction,cancelled,
                    inspection_running=True,after_commission=True)
            if before_entry:return _stage_and_finish(preparation,state,save,root,progress,instruction,cancelled)
            if recover_ram:
                save('launching-native-inspection')
                after_commission=bool(state.get('commissioning_returned'))
                proposal=_recover_inspection(preparation,root,progress,after_commission=after_commission)
                return _finish(preparation,state,save,root,progress,instruction,cancelled,
                    inspection_running=True,prepared_inspection=proposal,after_commission=after_commission)
            return _finish(preparation,state,save,root,progress,instruction,cancelled)
        except Exception as error:
            state.update(failed_phase=state['phase'],error_type=type(error).__name__,error=str(error));save('inspection-required');raise
        finally:instruction(dict(message=state.get('summary','Native setup receipts have been saved.'),can_stop=True))


def _resume_published_primary(preparation,state,save,root,progress,instruction,cancelled):
    # Validate all saved Root bytes and compiler-free bindings first. These
    # records never authorize physical writes: primary maintenance freshly
    # checks the live CLOSED Root, Apple source and every exact preimage.
    from tools.link.nano4_dfu import observe_image
    preparation,selected=_selection(preparation)
    if state.get('primary_transaction') or (root/'primary-install').exists():
        raise ValueError('Primary installation already started; inspect without replay')
    if Path(state['publication'])!=root/'initial-publication/publication.json':
        raise ValueError('Published Root belongs to a different setup')
    payload=maintenance.from_publication(preparation,state['publication'],root/'bound-primary-maintenance')
    report=prebuilt_json(selected['files']['inspection/monitor.json'])
    try:observed=observe_image(report,state['usb_location'],wait_seconds=3)
    except TimeoutError:
        save('waiting-primary-inspector',primary_monitor_recovery=True)
        _wait_dfu(state,save,progress,instruction,cancelled)
        initial.launch_inspection(preparation,root/'primary-inspection-dfu.json')
        observed=observe_image(report,state['usb_location'],wait_seconds=25)
    save('primary-inspector-verified',primary_monitor_observation=observed)
    instruction(dict(message='Freshly checking published recovery records and Apple startup before installation. Keep USB connected.',can_stop=False))
    return _install_published_primary(preparation,state,save,root,progress,payload=payload)


def connected_setups(links=()):
    """List resumable stock setups at their saved, present USB port.

    Windows metadata supplies a picker entry only. Resume independently
    verifies the BootROM or exact inspector before continuing installation.
    """
    from tools.studio.targets import TARGETS
    if TARGETS['nano4g-n58s'].get('stock_install_blocker'):
        return []
    candidates = [item for item in pending() if item['resume_kind'] in
                  ('stock-dfu', 'stock-inspection', 'primary-entry')]
    if not candidates:
        return []
    # A selected Link already identifies this Nano and scopes its saved operations.
    linked_ports = {link['port'].casefold() for link in links if link.get('port')}
    from tools.link.apple_dfu import interfaces
    from tools.link.nano4_dfu import _location
    locations = []
    for row in interfaces(pids=(0x1225,)):
        if ('apple:' + row['path']).casefold() in linked_ports:
            continue
        try:
            locations.append(_location(row['path']))
        except (OSError, RuntimeError, ValueError):
            continue
    found = []
    for item in candidates:
        try:
            state = _saved(item['transaction'])
            if state['usb_location'] in locations:
                found.append(item)
        except (OSError, ValueError, KeyError, TypeError):
            continue
    return found


def pending(*,installation_id=None,apple=False,disk_serial=None):
    scope=cache._scope().parent/'transactions';cache._guard(scope);found=[]
    for path in scope.glob('*/native-setup.json'):
        try:
            state=_saved(path)
            if apple and (not disk_serial or state.get('eject', {}).get('disk_serial') != disk_serial):
                continue
            kind=_resume_kind(path,state)
            if (kind is None or installation_id and state['installation_id']!=installation_id or
                    apple and kind not in ('stock-dfu','dfu','staged-files')):continue
            found.append(dict(transaction=str(path),installation_id=state['installation_id'],resume_kind=kind,
                label=('Verify installed native Nano · ' if kind=='startup' else 'Native Nano setup · ')+state['installation_id'][:12]))
        except (OSError,ValueError,KeyError,TypeError):continue
    return found
