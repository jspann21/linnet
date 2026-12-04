"""Install the prebuilt native Nano package from freshly inspected Apple storage.

Apple retains its authenticated boot image in three independent prefixes. The
existing native initializer and guarded primary owner perform all admission;
this coordinator does not infer NAND ownership from a Windows volume or receipt.
"""
import hashlib
import json
import os
from pathlib import Path
import struct
import zlib

from tools.studio import nano4_native_initial as package
from tools.studio import nano4_native_initial_cache as initial
from tools.studio import nano4_native_setup as setup
from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save


def empty_library():
    """Use the canonical PODB format for a Nano with no Linnet catalogue yet."""
    from tools.content.music import validate_database
    data=bytearray(129)
    struct.pack_into('<4sHH14I',data,0,b'PODB',1,128,129,0,0,0,0,0,
                     128,128,128,128,128,1,0,128)
    data[64:96]=hashlib.sha256(data[128:]).digest()
    struct.pack_into('<I',data,124,zlib.crc32(data[:124]))
    validate_database(bytes(data))
    return bytes(data)


def library(identity):
    from tools.content.guard import guarded_path
    from tools.content.music import MAX_DATABASE,validate_database
    path=Path(identity['root'])/'.LINNET/LIBRARY.PDB'
    guarded_path(path,Path(identity['root']))
    present=path.exists()
    data=cache._read(path,MAX_DATABASE) if present else empty_library()
    result=validate_database(data)
    return dict(library=dict(tracks=result['tracks'],library_sha256=data[64:96].hex()),
                library_file_sha256=hashlib.sha256(data).hexdigest(),library_present=present)


def check_library(identity,baseline):
    current=library(identity)
    if current!=baseline:
        raise ValueError('The Linnet catalogue changed during setup; preserve it and inspect the saved installation')


def _existing_prefixes(capture,files):
    """Recognize the complete Root-absent state left by an early refusal.

    This is a read-only shortcut. It never admits erasure or treats a saved
    inventory as a live preimage; inspect_stock and handoff still reread it.
    """
    from tools.link.nano4_boot_backup import _block
    from tools.link.nano4_apple_image import authenticate
    from tools.studio.nano4_native_stage import _expected
    capture=Path(capture);cache._guard(capture)
    observed=json.loads(cache._read(capture/'manifest.json',1024*1024))
    banks=observed['banks']
    if len(banks)!=4 or [bank['bank'] for bank in banks]!=[0,1,2,3]:
        raise ValueError('All four Nano startup blocks must be independently inspected')
    geometry=banks[0]['geometry']
    if (geometry['page_bytes']!=4096 or geometry['pages_per_block']!=128 or
            geometry['spare_bytes'] not in (128,218) or
            any(bank['geometry']!=geometry or bank['chip_id']!=banks[0]['chip_id'] or
                bank.get('independent_reads_match') is not True or
                bank['latest_context']['ways']!=1 or
                bank['latest_context']['block_zero_listed_in_pool'] is not True or
                bank['latest_context']['block_zero_in_ring'] is not False for bank in banks)):
        raise ValueError('Existing Apple prefix ownership is outside the inspected profile')
    apple=authenticate(files['apple/boot.img1'])
    if not apple['apple_signature_verified'] or not apple['published_installer_hash_match']:
        raise ValueError('Existing recovery prefixes require the authentic Apple image')
    expected=_expected(files,geometry)
    hashes=[]
    for bank,wanted in zip(banks,expected):
        data=_block(capture,bank['bank'],geometry);digest=hashlib.sha256(data).hexdigest()
        if digest!=bank['boot_block_sha256']:
            raise ValueError('Saved Apple prefix capture changed after inspection')
        if data!=wanted:return None
        hashes.append(digest)
    return dict(format='linnet-n58-existing-Apple-prefixes-v1',phase='verified',
        primary_canonical=True,secondary_prefixes_verified=True,native_namespace_absent=True,
        apple_image_sha256=apple['sha256'],apple_image_rows=(len(files['apple/boot.img1'])+1535)//1536,
        boot_sha256=hashes,
        persistent_writes=False,write_authority=False)


def _known_prefix_lineage(root,state,prefixes):
    """Use only a controlled completed prefix write followed by no Root attempt.

    Fresh physical equality remains mandatory. Missing or ambiguous history
    selects a new whole-block reclamation, never a retry of an old program.
    """
    serial=state.get('eject',{}).get('disk_serial');location=state.get('usb_location')
    if not serial or not location:return None
    try:
        entries=[]
        for path in Path(root).parent.glob('*/native-setup.json'):
            if path.parent==Path(root):continue
            r=json.loads(cache._read(path,1024*1024))
            if r.get('usb_location')!=location:continue
            other=r.get('eject',{}).get('disk_serial')
            if other and other!=serial:continue
            entries.append((path,r,path.stat().st_mtime_ns))
        candidates=[]
        for path,r,updated in entries:
            if (r.get('origin')!='apple' or r.get('eject',{}).get('disk_serial')!=serial or
                    r.get('root_publication_attempted') is not False or not r.get('files_verified') or
                    r.get('phase')!='inspection-required' or r.get('failed_phase')!='launching-native-inspection'):
                continue
            prefix_path=path.parent/'secondary-prefixes/prefixes.json'
            admission_path=path.parent/'native-inspection.admission.json'
            preparation_path=path.parent/'native-inspection.preparation.json'
            if not all(p.is_file() for p in (prefix_path,admission_path,preparation_path)):continue
            p=json.loads(cache._read(prefix_path,1024*1024))
            a=json.loads(cache._read(admission_path,65536));v=json.loads(cache._read(preparation_path,65536))
            if (p.get('phase')!='all-secondary-prefixes-verified' or p.get('complete') is not True or
                    p.get('primary_writes') is not False or p.get('Root_publication') is not False or
                    p.get('current_sha256')!=prefixes['boot_sha256'] or p.get('rows')!=prefixes['apple_image_rows'] or
                    sorted(t.get('target') for t in p.get('transactions',[]))!=[1,2,3] or
                    any(t.get('full_readback') is not True or t.get('completed_pages')!=list(range(p['rows']))
                        for t in p['transactions']) or a.get('compatible') is not False or
                    v.get('phase')!=9 or v.get('error') or v.get('ready')!=1):continue
            written=prefix_path.stat().st_mtime_ns
            # The Root owner journals intent before submission. Preserve an
            # FF-looking failed program as consumed even when no frame appears.
            unsafe=False
            for other,history,modified in entries:
                if modified<=written:continue
                if history.get('root_publication_attempted') is not False:
                    unsafe=True;break
                publication=other.parent/'initial-publication/publication.json'
                if publication.is_file():
                    pub=json.loads(cache._read(publication,1024*1024))
                    if pub.get('phase') not in ('prepared','cancelled-before-publication'):
                        unsafe=True;break
            logs=Path(os.environ.get('LOCALAPPDATA',Path.home()/'AppData/Local'))/'Packages/AppleInc.iTunes_nzyj5cx40ttqa/LocalCache/Roaming/Apple Computer/iTunes/iPod Updater Logs'
            if logs.is_dir() and any(log.stat().st_mtime_ns>written for log in logs.glob('iPodUpdater *.log')):
                unsafe=True
            if not unsafe:candidates.append((written,path,prefix_path,admission_path,preparation_path))
        if not candidates:return None
        _,path,*proofs=max(candidates,key=lambda c:c[0])
        return dict(format='linnet-n58-prefix-reuse-lineage-v1',transaction=str(path),
            files={str(p):hashlib.sha256(cache._read(p,1024*1024)).hexdigest() for p in (path,*proofs)},
            no_later_Root_attempt=True,write_authority=False)
    except (OSError,ValueError,KeyError,TypeError):
        return None


def readonly_backup_preflight(root):
    """A backup writer cannot have run before its plan exists."""
    folder=Path(root)/'stock-Apple-backup';cache._guard(folder)
    if not folder.is_dir() or {p.name for p in folder.iterdir()} != {'preflight'}:
        return False
    preflight=folder/'preflight';cache._guard(preflight)
    if not preflight.is_dir():return False
    for path in preflight.rglob('*'):cache._guard(path)
    return True


def continue_prepared(preparation,state,save,root,progress,instruction,cancelled,*,inspection_running=False):
    """Continue only before the first inspection; later mutations are one-shot."""
    from tools.link import nano4_prefix,nano4_boot_backup
    from tools.link.apple_dfu import interfaces
    from tools.link.nano4_dfu import _location
    from tools.studio.nano4_setup import Cancelled
    artifacts=preparation.parent/'artifacts'
    if inspection_running:
        if cancelled():raise Cancelled('Stopped before observing the saved Nano inspector')
        save('observing-stock-inspection')
        progress('Checking the previously started Nano inspector without repeating its transfer...')
        initial.observe_inspection(preparation,root/'stock-inspection.json',state['usb_location'],
            root/'stock-inspection-observation.json')
    else:
        setup._wait_dfu(state,save,progress,instruction,cancelled)
        rows=interfaces(pids=(0x1225,))
        if len(rows)!=1 or _location(rows[0]['path'])!=state['usb_location']:
            raise ValueError('Expected the selected Nano at its original USB location')
        save('launching-stock-inspection',port='apple:'+rows[0]['path'])
        initial.launch_inspection(preparation,root/'stock-inspection.json')
    instruction(dict(message='Verifying and preserving Apple recovery. Keep USB connected.',can_stop=False))
    backup=root/'stock-Apple-backup'
    if backup.exists():
        if not readonly_backup_preflight(root):
            raise ValueError('Existing Apple backup has a possible writer plan; inspect it without replay')
        import secrets
        archived=root/('stock-Apple-backup-readonly-'+secrets.token_hex(8))
        if (backup.resolve().parent!=root.resolve() or archived.resolve().parent!=root.resolve() or archived.exists()):
            raise ValueError('Read-only preflight archive is outside this transaction')
        backup.rename(archived)
        state.setdefault('readonly_preflight_archives',[]).append(str(archived))
    save('stock-backup-attempted')
    try:
        nano4_boot_backup.backup(artifacts/'inspection',artifacts/'maintenance/backup',root/'stock-Apple-backup',
            return_to_inspection=True)
    except nano4_boot_backup.NoAppleBackupCandidate:
        # A prior inspection refusal can leave three already-correct prefixes
        # with erased tails. They need neither another backup nor retirement.
        prefixes=_existing_prefixes(root/'stock-Apple-backup/preflight',initial.inputs(preparation)['files'])
        if prefixes is not None:
            _save(root/'existing-Apple-prefixes.json',prefixes,durable=True)
            lineage=_known_prefix_lineage(root,state,prefixes)
            if lineage is None:
                # Exact FF tails alone do not establish an unused program
                # lease. Reclaim one secondary at a time through the normal
                # native owner, preserving other authentic Apple sources.
                folder,plan=nano4_prefix.prepare(artifacts/'inspection',artifacts/'maintenance/prefix',
                    artifacts/'apple/boot.img1',artifacts/'apple/boot.img1',root/'secondary-prefixes',
                    reclaim_existing=True)
                if cancelled():raise Cancelled('Stopped before reclaiming Apple recovery prefixes. Keep the setup receipts.')
                save('secondary-prefixes-attempted',existing_prefixes=prefixes)
                nano4_prefix.apply(folder,plan,artifacts/'inspection',artifacts/'maintenance/prefix',progress=progress)
            else:
                save('secondary-prefixes-verified',existing_prefixes=prefixes,prefix_reuse_lineage=lineage)
                progress('Existing Apple recovery copies verified. Checking storage for Linnet installation...')
            proof=setup.staging.inspect_stock(preparation,root/'native-predecessor')
            save('predecessor-verified',preflight=proof)
            return setup._stage_and_finish(preparation,state,save,root,progress,instruction,cancelled)
        from tools.link import nano4_restored_cleanup as retirement
        # This exception is raised by read-only preparation, before any writer
        # is loaded. Every other backup failure retains its original owner.
        evidence=retirement.audit(root/'stock-Apple-backup/preflight')
        if not (artifacts/'maintenance/restored/monitor.json').is_file():
            raise ValueError('Apple was restored, but the previous Linnet namespace remains. '
                'Use a Nano installation package with restored-Apple cleanup support; saved files are retained.')
        save('restored-Apple-retirement-attempted',discarded_installation_id=evidence['installation_id'])
        instruction(dict(message='Preserving Apple startup and clearing the previous Linnet startup records. Keep USB connected.',can_stop=False))
        proof=retirement.cleanup(artifacts/'inspection',artifacts/'maintenance/restored',
            root/'stock-Apple-backup/preflight',root/'restored-Apple-retirement',progress=progress)
        save('restored-Apple-retirement-verified',retirement=proof)
        progress('Previous Linnet startup records cleared. Verifying and preserving Apple recovery copies...')
        nano4_boot_backup.backup(artifacts/'inspection',artifacts/'maintenance/backup',root/'stock-Apple-backup-clean',
            return_to_inspection=True)
    progress('Checking stock startup and preserving the authentic Apple recovery copies...')
    folder,plan=nano4_prefix.prepare(artifacts/'inspection',artifacts/'maintenance/prefix',
        artifacts/'apple/boot.img1',artifacts/'apple/boot.img1',root/'secondary-prefixes')
    if cancelled():raise Cancelled('Stopped before preparing the Apple recovery prefixes. Keep the setup receipts.')
    instruction(dict(message='Preparing Apple recovery copies. Keep USB connected.',can_stop=False))
    save('secondary-prefixes-attempted')
    nano4_prefix.apply(folder,plan,artifacts/'inspection',artifacts/'maintenance/prefix',progress=progress)
    progress('Apple recovery copies verified. Checking storage for Linnet installation...')
    proof=setup.staging.inspect_stock(preparation,root/'native-predecessor')
    save('predecessor-verified',preflight=proof)
    return setup._stage_and_finish(preparation,state,save,root,progress,instruction,cancelled)


def install(package_path,identity,*,expected_sha256=None,progress=lambda message:None,
            instruction=lambda event:None,cancelled=lambda:False):
    from tools.content.media_volume import refresh
    from tools.content.publish import _exclusive
    from tools.link.eject import eject
    from tools.studio.nano4_setup import _apple_location
    package.require_stock_install()
    selected=package.load(package_path,expected_sha256=expected_sha256)
    from tools.studio.nano4_native_media import is_stock_nano
    identity=refresh(identity)
    if not is_stock_nano(identity):
        raise ValueError('Select the connected Nano running Apple firmware')
    location=_apple_location(identity.get('usb_pnp_id',''))
    ready=initial.prepare(package_path,progress=progress)
    if ready['package_sha256']!=selected['sha256']:raise ValueError('Selected Nano package changed')
    preparation=Path(ready['path']);root=Path(initial.transaction_directory(preparation))
    journal=root/'native-setup.json'
    state=dict(format=setup.FORMAT,phase='selected',origin='apple',preparation=str(preparation),
        package_sha256=selected['sha256'],installation_id=ready['installation_id'],usb_location=location,
        ordinary_installation=False,automatic_mutation_replay=False,root_publication_attempted=False,
        installation_complete=False,full_bringup_complete=False)
    def save(phase,**values):state.update(phase=phase,**values);_save(journal,state,durable=True)
    with _exclusive(dict(volume_unique_id='linnet-nano4-native-setup')),cache._exclusive(root):
        _save(journal,state,replace=False,durable=True)
        try:
            if cancelled():raise RuntimeError('Nano setup stopped before eject')
            with _exclusive(identity):
                identity=refresh(identity)
                save('stock-baseline-verified',baseline=library(identity))
                state['eject']=eject(identity['disk_number'],identity['disk_serial'])
                if not state['eject'].get('ejected'):raise RuntimeError('Windows could not safely eject the Nano')
            save('stock-ejected')
            return continue_prepared(preparation,state,save,root,progress,instruction,cancelled)
        except Exception as error:
            state.update(failed_phase=state['phase'],error_type=type(error).__name__,error=str(error))
            save('inspection-required');raise
        finally:instruction(dict(message=state.get('summary','Nano installation receipts have been saved.'),can_stop=True))
