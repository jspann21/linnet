"""Bind an exclusive native MSC volume to its confirmed Link handoff.

Host receipts admit media-file operations only. Root, boot confirmation and
physical write ownership remain entirely with the running native firmware.
Apple volumes and unverified initial installations do not use this path.
"""
import hashlib
import secrets
from pathlib import Path
from tools.studio import nano4_setup_cache as cache
from tools.studio.installer import _save

FORMAT='linnet-n58-native-media-handoff-v1'
BINDING=('disk_number','disk_serial','disk_unique_id','disk_bytes','partition_number',
         'partition_offset','partition_bytes','sector_bytes','root','volume_unique_id',
         'volume_serial','filesystem','pnp_id','native_target_id','usb_pnp_id','target_id')

def is_stock_nano(identity):
    """Match an identified Apple-mode volume using the target's USB descriptor."""
    if not identity or identity.get('target_id') != 'nano4g-n58s' or identity.get('native_target_id'):
        return False
    from tools.studio.targets import TARGETS
    retail = TARGETS['nano4g-n58s']['retail']
    expected_usb = f"{retail['usb_vid']:04X}:{retail['usb_pid']:04X}"
    return (identity.get('usb_vid_pid') == expected_usb and
            identity.get('model_identity_status') != 'conflict' and not identity.get('model_identity_conflict'))


def _digest(value):
    return isinstance(value,str) and len(value)==64 and all(c in '0123456789abcdef' for c in value) and value not in ('0'*64,'f'*64)

def _scope():
    return cache._scope().parent/'native-media'

def _admit(identity,state):
    if (not isinstance(identity,dict) or not isinstance(state,dict)):
        raise ValueError('Invalid native media handoff identity')
    if (identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='os' or
        not identity.get('healthy') or not identity.get('capabilities',0)&32 or
        state.get('state')!=1 or not state.get('startup_confirmed') or
        not state.get('native_write_candidate_ready') or state.get('attempt_pending') is not False or
        state.get('root_masks')!=0x707 or type(state.get('running_slot')) is not int or state['running_slot'] not in (0,1) or
        state.get('confirmed_slot')!=state['running_slot'] or
        state.get('running_generation')!=identity.get('generation') or
        not all(_digest(state.get(k)) for k in ('installation_id','root_sha256','recovery_sha256'))):
        raise ValueError('Native media requires a confirmed, fully recovered running installation')
    slots=state.get('slots')
    if not isinstance(slots,list) or len(slots)!=2 or not isinstance(slots[state['running_slot']],dict):
        raise ValueError('Invalid native media slot inventory')
    slot=slots[state['running_slot']]
    if (not _digest(slot.get('build_id')) or not _digest(slot.get('sha256')) or
        slot['build_id']!=identity.get('build_id') or slot['sha256']!=identity.get('image_sha256') or
        type(slot.get('bytes')) is not int or not 192<=slot['bytes']<=0x400000 or
        slot['bytes']!=state.get('running_image_bytes')):
        raise ValueError('Native media executing image differs from its confirmed slot')
    return slot

def prepare(identity,state):
    """Save the exact handoff before one deferred REBOOT_DISK request."""
    _admit(identity,state)
    folder=_scope()/state['installation_id'];cache._guard(folder);folder.mkdir(parents=True,exist_ok=True)
    path=folder/(secrets.token_hex(16)+'.json')
    record=dict(format=FORMAT,phase='entry-attempted',identity=identity,native=state,
                automatic_mutation_replay=False,installation_complete=False)
    _save(path,record,durable=True);return path

def acknowledgement_uncertain(path,error):
    record=_saved(path)
    if record['phase']!='entry-attempted':raise ValueError('Native media handoff already completed')
    record['entry_acknowledgement']='uncertain';record['detail']=str(error)
    _save(Path(path),record,durable=True)

def _saved(path):
    path=Path(path);cache._guard(path)
    if not path.resolve().is_relative_to(_scope().resolve()):raise ValueError('Native media receipt is outside its cache')
    from tools.studio.nano4_prebuilt import _json
    record=_json(cache._read(path,1024*1024))
    if (not isinstance(record,dict) or record.get('format')!=FORMAT or record.get('automatic_mutation_replay') is not False or
        record.get('phase') not in ('entry-attempted','mounted') or
        record.get('installation_complete')!=(record.get('phase')=='mounted')):
        raise ValueError('Invalid native media handoff receipt')
    _admit(record.get('identity'),record.get('native'))
    if path.parent.name!=record['native']['installation_id'] or path.suffix!='.json':
        raise ValueError('Native media receipt is stored under a different installation')
    return record

def _match(record,identity):
    from tools.studio.targets import TARGETS
    state=record['native'];serial=state['installation_id'][:16].upper();spec=TARGETS['nano4g-n58s']['native_storage']
    expected=f"USB\\VID_{spec['usb_vid']:04X}&PID_{spec['usb_pid']:04X}\\{serial}"
    if (identity.get('target_id')!='nano4g-n58s' or identity.get('native_target_id')!='nano4g-n58s' or
        identity.get('linnet_usb_serial')!=serial or identity.get('disk_serial')!=serial or
        identity.get('usb_pnp_id')!=expected or identity.get('filesystem')!='FAT32' or
        identity.get('sector_bytes') not in spec['sector_bytes'] or
        not all(identity.get(k) is not None for k in BINDING)):
        raise ValueError('Mounted native Nano does not match its confirmed Link handoff')

def _files(record,identity):
    from tools.content.publish import _plain
    from tools.studio.nano4_native_update import _image
    root=Path(identity['root']);folder=root/'.LINNET';_plain(folder,root)
    state=record['native'];slot=_admit(record['identity'],state)
    recovery=folder/'RECOVERY.LOS';_plain(recovery,root)
    if not recovery.is_file() or not 192<=recovery.stat().st_size<=0x400000:
        raise ValueError('Native recovery file is missing or has an invalid size')
    with recovery.open('rb') as reader:recovery_sha=hashlib.file_digest(reader,'sha256').hexdigest()
    if recovery_sha!=state['recovery_sha256']:raise ValueError('Native recovery file differs from the installed recovery binding')
    image=folder/f"OS{state['running_slot']}.LOS";_plain(image,root)
    if image.stat().st_size!=0x400000:raise ValueError('Native OS slot is not completely preallocated')
    with image.open('rb') as reader:data=reader.read(slot['bytes'])
    info=_image(data)
    if (hashlib.sha256(data).hexdigest()!=slot['sha256'] or info['build_id']!=slot['build_id']):
        raise ValueError('Mounted native OS differs from the confirmed executing image')
    return dict(recovery_sha256=recovery_sha,slot=state['running_slot'],bytes=len(data),image_sha256=slot['sha256'])

def bind(path,identity):
    """Independently refresh the mounted volume, verify its native files, save."""
    from tools.content.media_volume import refresh
    record=_saved(path);_match(record,identity);current=refresh(identity);_match(record,current)
    proof=_files(record,current)
    record.update(phase='mounted',installation_complete=True,mounted={k:current[k] for k in BINDING},files=proof)
    _save(Path(path),record,durable=True);return current

def require(identity):
    """Admit only the same mounted volume and exact verified native file set."""
    serial=identity.get('linnet_usb_serial','')
    if not serial or identity.get('native_target_id')!='nano4g-n58s':raise ValueError('Select the native Nano volume')
    candidates=[]
    scope=_scope();cache._guard(scope)
    if scope.exists():
        for folder in scope.iterdir():
            if folder.name[:16].upper()==serial and _digest(folder.name):
                cache._guard(folder);candidates.extend(folder.glob('*.json'))
    for path in sorted(candidates,key=lambda p:p.stat().st_mtime_ns,reverse=True):
        try:
            record=_saved(path)
            _match(record,identity)
            if record['phase']=='entry-attempted':
                # Resume only independent mounted-volume/file observation. No
                # reboot or deferred command is ever repeated from this journal.
                bind(path,identity);record=_saved(path)
            if any(record['mounted'].get(k)!=identity.get(k) for k in BINDING):continue
            _files(record,identity);return dict(state='installed',native=True,installation_id=record['native']['installation_id'],receipt=str(path),build_id=record['identity']['build_id'],profile=record['identity']['profile'],confirmed_slot=record['native']['running_slot'],candidate_pending=False,images=[dict(slot=record['native']['running_slot'],build_id=record['identity']['build_id'],profile=record['identity']['profile'])])
        except (OSError,ValueError,KeyError,TypeError):continue
    raise ValueError('Open this Nano from its confirmed Linnet Link session before managing media')


def diagnostic_binding(identity):
    """Bind read-only SCSI diagnostics when a failed disk cannot reread files.

    This never admits file writes, maintenance BEGIN or a changed mounted
    identity. The device response must still match the saved build and boot.
    """
    serial=identity.get('linnet_usb_serial','')
    if not serial or identity.get('native_target_id')!='nano4g-n58s':
        raise ValueError('Select the same native Nano volume for diagnostics')
    scope=_scope();cache._guard(scope)
    candidates=[]
    if scope.exists():
        for folder in scope.iterdir():
            if folder.name[:16].upper()==serial and _digest(folder.name):
                cache._guard(folder);candidates.extend(folder.glob('*.json'))
    for path in sorted(candidates,key=lambda p:p.stat().st_mtime_ns,reverse=True):
        try:
            record=_saved(path);_match(record,identity)
            if record['phase']!='mounted' or any(record['mounted'].get(k)!=identity.get(k) for k in BINDING):continue
            return dict(receipt=str(path),installation_id=record['native']['installation_id'],
                        diagnostic_only=True,write_authority=False)
        except (OSError,ValueError,KeyError,TypeError):continue
    raise ValueError('No exact mounted native handoff is available for diagnostics')

def assessment(identity):
    """Native Root owns firmware changes; mounted media never uses BOOT files."""
    from tools.studio.targets import TARGETS
    from tools.studio.installer import _now
    spec=TARGETS['nano4g-n58s']
    try:
        installed=require(identity);action='installed'
        summary='Your Nano is ready for media. Eject it to return to Linnet Link for software updates.'
    except (OSError,ValueError) as error:
        installed=dict(state='invalid',native=True,detail=str(error),images=[]);action='attention';summary=str(error)
    from tools.studio.nano4_native_remove import support as removal_support
    removable=action=='installed' and removal_support(installed['build_id'], identity=identity)
    from tools.content.media_trash import summary as trash_summary
    trash = trash_summary(identity) if action == 'installed' else {}
    removal = dict(available=removable, previous='Apple iPod software' if removable else None,
                   detail='Restore Apple startup and remove Linnet software and settings.' if removable else
                          'Apple restoration could not be verified for this installation.')
    if removable and (trash['count'] or trash['unreadable']):
        removal.update(available=False, blocker='trash',
                       detail='Review Trash and restore or empty its contents before removing Linnet.')
    return dict(checked_at=_now(),identity=identity,target=dict(id='nano4g-n58s',name=spec['name'],installer_enabled=False,boot_layout='native-root',wrapper_model='NONE'),
        retail_os=False,linnet=installed,rockbox=dict(present=False,boot_file='',boot_file_present=False,model_code=None,compatible=False,selector_compatible=False),
        other_installations=[],boot_options=[dict(id='linnet',kind='linnet',label='Linnet',detail='Confirmed native installation',active=action=='installed',selectable=False,chooser_available=False)],
        installation_methods=[],default_installation_method=None,
        uninstall=removal,
        recovery=None,resume=None,action=action,strategy='nano4-native-media',summary=summary,trash=trash,classic_setup=None,
        preservation=dict(formats_disk=False,repartitions_disk=False,deletes_media=False,overwrites_existing_linnet_files=False,archives_previous_linnet=False,preserves_settings=True,preserves_media_libraries=True,archive_contains_superseded_system_files_only=True,original_boot_backed_up=False))
