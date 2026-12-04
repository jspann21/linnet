"""Standard Linnet Link stream over the Nano's installed Apple Windows driver.

No DFU downloads or persistent writes. Discovery requires the native Link USB
revision before issuing a connection reset. Every command retains the normal
Session CRC, sequence, acknowledgement and ambiguous-outcome rules.
"""
import os
import time
from pathlib import Path

from .apple_dfu import AppleDFU, interfaces


def decode_storage_state(raw, identity):
    """Validate a live native observation; this grants no installation rights."""
    import struct,zlib
    if (identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='os' or
            len(raw)!=416 or raw[:8]!=b'LNN4OSW1' or any(raw[392:408]) or
            zlib.crc32(raw[:412])!=struct.unpack_from('<I',raw,412)[0]):
        raise ValueError('Invalid Nano native storage observation')
    version,size,schema,state,phase,error,epoch,ownership,flags,reserved=struct.unpack_from('<10I',raw,8)
    root_generation,=struct.unpack_from('<Q',raw,48)
    boot_generation,attempts,confirmed,candidate,pending,running,length,masks=struct.unpack_from('<8I',raw,56)
    sectors,=struct.unpack_from('<Q',raw,88)
    running_generation,=struct.unpack_from('<I',raw,408)
    slot_bytes=struct.unpack_from('<2I',raw,192)
    slot_build=[raw[200+32*n:232+32*n].hex() for n in range(2)]
    slot_sha=[raw[264+32*n:296+32*n].hex() for n in range(2)]
    nonempty=lambda value: value not in (bytes(32),bytes([255])*32)
    if (version!=1 or size!=416 or schema!=4 or state>2 or phase>52 or reserved or
            flags&~2047 or (flags&1024 and not flags&64) or not 0<epoch<0xffffffff or ownership>4 or
            confirmed not in (0,1,255) or candidate not in (0,1,255) or running not in (0,1,255) or
            pending>1 or masks&~0x707 or ((masks>>8)&~masks&7)):
        raise ValueError('Unsupported Nano native storage state')
    if flags&1 and (running>1 or not 132<=length<=0x400000 or
            raw[160:192].hex()!=identity['image_sha256'] or running_generation!=identity['generation']):
        raise ValueError('Nano native observation belongs to a different executing image')
    if flags&2 and (not 0<root_generation<0xffffffffffffffff or ownership!=3 or
            not all(nonempty(raw[at:at+32]) for at in (96,128,328,360)) or
            not flags&1 or boot_generation<running_generation or
            (pending and candidate>1) or (candidate!=255 and candidate==confirmed) or
            slot_bytes[running]!=length or slot_build[running]!=identity['build_id'] or
            slot_sha[running]!=identity['image_sha256']):
        raise ValueError('Nano native Root and executing image disagree')
    for n,count in enumerate(slot_bytes):
        if (count and (not 132<=count<=0x400000 or not nonempty(bytes.fromhex(slot_build[n])) or
                not nonempty(bytes.fromhex(slot_sha[n])))) or (not count and
                (slot_build[n]!='0'*64 or slot_sha[n]!='0'*64)):
            raise ValueError('Invalid Nano native slot identity')
    if flags&8 and (not flags&2 or masks!=0x707):
        raise ValueError('Invalid Nano native Root mirror claim')
    if state==1 and (flags&31!=31 or not sectors or error or flags&768):
        raise ValueError('Invalid Nano native readiness claim')
    if flags&64 and (state!=1 or not flags&32):
        raise ValueError('Invalid Nano native write-candidate claim')
    if flags&128 and flags&32:
        raise ValueError('Conflicting Nano startup confirmation state')
    if flags&32 and flags&2 and (pending or confirmed!=running):
        raise ValueError('Nano startup confirmation belongs to another slot')
    return dict(format='linnet-nano4-native-storage-observation-v1',state=state,
        state_name=('recovering','ready','failed')[state],phase=phase,error=error,source_epoch=epoch,
        flags=flags,root_generation=root_generation,root_sha256=raw[96:128].hex(),
        installation_id=raw[128:160].hex(),
        boot_generation=boot_generation,running_generation=running_generation,attempts=attempts,
        confirmed_slot=confirmed,candidate_slot=candidate,attempt_pending=bool(pending),running_slot=running,
        running_image_bytes=length,media_sectors=sectors,root_masks=masks,
        slots=[dict(bytes=slot_bytes[n],build_id=slot_build[n],sha256=slot_sha[n]) for n in range(2)],
        recovery_build=raw[328:360].hex(),recovery_sha256=raw[360:392].hex(),
        startup_confirmed=bool(flags&32 and flags&2),native_write_candidate_ready=bool(flags&64),
        paired_recovery_ready=bool(flags&1024),
        hardware_qualified=False,installation_authorized=False)


def storage_state(session, identity):
    from .protocol import Command
    if not getattr(session.transport,'native_storage',False):
        raise ValueError('This Nano does not advertise Root-aware native storage')
    return decode_storage_state(session.request(Command.NANO4_STORAGE_STATE),identity)


def decode_lease_state(raw, identity, storage):
    """Decode only an idle current publication; this grants no device action."""
    import struct,zlib
    if (identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='os' or
            not identity.get('healthy') or storage.get('state')!=1 or
            not storage.get('startup_confirmed') or storage.get('root_masks')!=0x707 or
            not isinstance(raw,bytes) or len(raw)!=640 or raw[:8]!=b'LNN4LSE1' or
            struct.unpack_from('<2I',raw,8)!=(1,640) or any(raw[253:256]) or any(raw[576:636]) or
            zlib.crc32(raw[:636])!=struct.unpack_from('<I',raw,636)[0]):
        raise ValueError('Invalid native Nano lease observation')
    generation,epoch=struct.unpack_from('<2I',raw,120)
    number,units,verified=struct.unpack_from('<QII',raw,224)
    retired=int.from_bytes(raw[240:250],'little');members=list(raw[250:253])
    root_generation=struct.unpack_from('<Q',raw,112)[0]
    if (raw[16:48].hex()!=identity['build_id'] or generation!=identity['generation'] or
            generation!=storage['running_generation'] or not 0<epoch<0xffffffff or epoch!=storage['source_epoch'] or
            raw[48:80].hex()!=storage['installation_id'] or raw[80:112].hex()!=storage['root_sha256'] or
            root_generation!=storage['root_generation'] or not 0<number<0xffffffffffffffff or
            not 7<=units<=80 or verified!=7 or retired>>units or units-retired.bit_count()<7 or
            len(set(members))!=3 or any(m>=units or retired&(1<<m) for m in members) or
            any(raw[n:n+32]in(bytes(32),b'\xff'*32)for n in(16,48,80,128,160)) or
            any(raw[256+4*units:576])):
        raise ValueError('Native lease identity, retirement mask or publication differs')
    mapping=[];seen=set()
    for index in range(units):
        block,ce,flags=struct.unpack_from('<HBB',raw,256+4*index)
        is_retired=bool(retired&(1<<index));active=index in members
        if (not 1<=block<8192 or ce>=4 or flags!=(int(is_retired)|int(active)<<1) or
                (ce,block)in seen):
            raise ValueError('Invalid native lease physical-domain mapping')
        seen.add((ce,block));mapping.append(dict(unit=index,ce=ce,block=block,retired=is_retired,active=active))
    return dict(format='linnet-n58-native-lease-observation-v1',build_id=identity['build_id'],
        installation_id=storage['installation_id'],root_sha256=storage['root_sha256'],root_generation=root_generation,
        running_generation=generation,source_epoch=epoch,lease_sha256=raw[128:160].hex(),
        snapshot_sha256=raw[160:192].hex(),parent_sha256=raw[192:224].hex(),lease_number=number,
        metadata_units=units,verified_leases=verified,retired_mask=raw[240:250].hex(),
        retired_units=retired.bit_count(),members=members,units=mapping,
        diagnostic_only=True,write_authority=False)


def lease_state(session, identity):
    """Read the installed OS's idle lease report; never probe older images."""
    from .protocol import Command
    before=storage_state(session,identity)
    result=decode_lease_state(session.request(Command.NANO4_LEASE_STATE),identity,before)
    after=storage_state(session,identity)
    if any(before[k]!=after[k]for k in('installation_id','root_sha256','root_generation','running_generation','source_epoch')):
        raise ValueError('Nano storage changed during lease observation')
    return result


def begin_native_update(session, image, expected_sha256, *, staged, expected_root_sha256,
                        expected_installation_id, before_admission=None):
    """Private native inactive-slot update over normal Windows Link.

    The caller pins complete bytes from its selected package. This admission
    is separate from direct RAM boot and from the generic v3 Boot-file updater.
    The returned receipt means accepted; poll, restart and confirm the new OS.
    An uncertain acknowledgement must be inspected through a fresh session.
    """
    import hashlib, struct
    from tools.studio.nano4_native_update import _image
    from .identity import decode
    from .protocol import Command
    from .session import AmbiguousCommand
    if not getattr(session.transport,'native_storage',False):
        raise ValueError('Select a Root-aware Nano OS for native update')
    if (not isinstance(image,bytes) or not 192<=len(image)<=0x400000 or
            not isinstance(expected_sha256,str) or len(expected_sha256)!=64 or
            hashlib.sha256(image).hexdigest()!=expected_sha256):
        raise ValueError('Native update package image hash or extent differs')
    info=_image(image)
    identity=decode(session.hello());before=storage_state(session,identity)
    if before['root_sha256']!=expected_root_sha256 or before['installation_id']!=expected_installation_id:
        raise ValueError('Native Nano installation changed before update admission')
    if (identity['target_id']!='nano4g-n58s' or identity['image_kind']!='os' or not identity['healthy'] or
            before['state']!=1 or not before['startup_confirmed'] or
            not before['native_write_candidate_ready'] or before['candidate_slot']!=255 or
            before['attempt_pending']):
        raise ValueError('Confirm the current native Nano startup before updating')
    if native_update_state(session,identity)['state']!=0:
        raise ValueError('Inspect the existing native update before submitting another image')
    if (not isinstance(staged,dict) or staged.get('format')!='linnet-n58-bulk-ram-upload-v1' or
            staged.get('phase')!='loader-verified' or staged.get('volatile') is not True or
            staged.get('durable_media_prefix') is not False or staged.get('RAM_boot_enabled') is not False or
            staged.get('NAND_update_submitted') is not False or staged.get('bytes')!=len(image) or
            staged.get('sha256')!=expected_sha256 or staged.get('generation')!=identity['generation'] or
            staged.get('installation_id')!=before['installation_id'] or staged.get('root_sha256')!=before['root_sha256'] or
            staged.get('source_epoch')!=before['source_epoch'] or not isinstance(staged.get('nonce'),str) or
            len(staged['nonce'])!=32 or any(c not in'0123456789abcdef'for c in staged['nonce']) or
            staged['nonce'] in('0'*32,'f'*32)):
        raise ValueError('Bulk RAM receipt does not match this normal native update')
    transfer=dict(staged)
    request=struct.pack('<II',identity['generation'],len(image))+bytes.fromhex(before['root_sha256'])+bytes.fromhex(expected_sha256)
    if before_admission is not None:
        before_admission()
    reply=session.request(Command.NANO4_UPDATE_BEGIN,request,timeout=120)
    if reply!=request:
        session.poisoned=True
        raise AmbiguousCommand('Native update acknowledgement differs; inspect state without repeating it')
    return dict(phase='accepted',target_id='nano4g-n58s',image_sha256=expected_sha256,
        build_id=info['build_id'],bytes=len(image),slot=before['confirmed_slot']^1,
        previous_root_sha256=before['root_sha256'],installation_id=before['installation_id'],identity=identity,transfer=transfer,
        startup_confirmed=False,hardware_qualified=False)


def native_update_state(session, identity, *, expected=None):
    """Read publication state; completion is OFFER, not a healthy new boot."""
    import struct
    from .protocol import Command
    if not getattr(session.transport,'native_storage',False):
        raise ValueError('Select a Root-aware Nano update connection')
    raw=session.request(Command.NANO4_UPDATE_STATE)
    if len(raw)!=420:
        raise ValueError('Invalid Nano native update observation extent')
    state,=struct.unpack_from('<I',raw)
    if state>3:
        raise ValueError('Invalid Nano native update phase')
    storage=decode_storage_state(raw[4:],identity)
    if state==2:
        slot=storage['candidate_slot']
        if (storage['state']!=0 or storage['phase']!=7 or storage['error'] or storage['attempt_pending'] or
                slot not in (0,1) or storage['confirmed_slot']!=storage['running_slot'] or
                storage['flags']&63!=63 or storage['flags']&960):
            raise ValueError('Native update lacks a complete independently recovered OFFER')
        if expected is not None and (slot!=expected['slot'] or
                storage['slots'][slot]!=dict(bytes=expected['bytes'],build_id=expected['build_id'],sha256=expected['image_sha256']) or
                expected.get('installation_id',storage['installation_id'])!=storage['installation_id']):
            raise ValueError('Native update publication differs from the accepted image')
    return dict(state=state,state_name=('absent','running','offered','failed')[state],
        storage=storage,requires_restart=state==2,installation_complete=False)


def decode_recovery_state(raw, identity):
    """Inspect the recovery kernel without attributing OS startup health."""
    import struct,zlib
    if (not isinstance(raw,bytes) or len(raw)!=256 or raw[:8]!=b'LNN4RLS1' or
            identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='boot' or
            identity.get('generation')!=0 or identity.get('capabilities',0)&~9 or identity.get('healthy') or
            any(raw[248:252]) or zlib.crc32(raw[:252])!=struct.unpack_from('<I',raw,252)[0]):
        raise ValueError('Invalid dedicated Nano recovery observation')
    version,size,phase,error,epoch,ownership,flags,reserved=struct.unpack_from('<8I',raw,8)
    root_generation,=struct.unpack_from('<Q',raw,40)
    boot_generation,attempts,confirmed,candidate,pending,masks,usb,tail=struct.unpack_from('<8I',raw,48)
    slots=struct.unpack_from('<2I',raw,208)
    nonempty=lambda data:data not in (bytes(32),b'\xff'*32)
    identities=[raw[n:n+32] for n in (80,112,144,176)]
    running_build=raw[216:248]
    if (version not in (1,2) or size!=256 or phase>64 or not 0<epoch<0xffffffff or
            (version==1 and any(running_build)) or
            (version==2 and (not nonempty(running_build) or running_build.hex()!=identity.get('build_id'))) or
            ownership>4 or flags&~127 or (flags&96 and version!=2) or reserved or tail or
            confirmed not in (0,1,255) or candidate not in (0,1,255) or pending>1 or
            masks&~0x707 or ((masks>>8)&~masks&7) or
            any(n and not 132<=n<=0x400000 for n in slots)):
        raise ValueError('Invalid Nano recovery fields')
    if flags&1:
        if (not 0<root_generation<0xffffffffffffffff or not ownership or usb not in (512,4096) or
                not masks&7 or not all(map(nonempty,identities)) or
                (pending and candidate==255) or (candidate!=255 and candidate==confirmed) or
                (confirmed<2 and not slots[confirmed]) or (candidate<2 and not slots[candidate])):
            raise ValueError('Nano recovery Root identity or Boot state differs')
    elif (root_generation or ownership or boot_generation or attempts or pending or masks or usb or
            confirmed!=255 or candidate!=255 or any(slots) or identities[0]!=bytes(32)):
        raise ValueError('Nano recovery claimed unselected Root fields')
    if ((flags&2 and (not flags&1 or masks!=0x707)) or
            (flags&4 and (not flags&1 or ownership not in (2,3)))):
        raise ValueError('Invalid Nano recovery mirror or native-mount claim')
    state=dict(format=f'linnet-nano4-recovery-link-observation-v{version}',phase=phase,error=error,
        source_epoch=epoch,ownership=ownership,root_selected=bool(flags&1),
        mirrors_pristine=bool(flags&2),native_recovered=bool(flags&4),unsafe=bool(flags&8),
        root_generation=root_generation,boot_generation=boot_generation,attempts=attempts,
        confirmed_slot=confirmed,candidate_slot=candidate,attempt_pending=bool(pending),
        root_masks=masks,usb_logical_bytes=usb,slot_bytes=list(slots),
        root_sha256=identities[0].hex(),installation_id=identities[1].hex(),
        recovery_build_id=identities[2].hex(),recovery_sha256=identities[3].hex(),
        software_selection_supported=bool(flags&16),
        apple_storage_preparation_supported=bool(flags&32),
        apple_boot_restoration_supported=bool(flags&64),
        startup_confirmed=False,write_authority=False,hardware_qualified=False)
    if version==2:
        state['active_recovery_build_id']=running_build.hex()
    return state


def recovery_state(session,identity):
    from .protocol import Command
    if not getattr(session.transport,'native_recovery',False):
        raise ValueError('Select the dedicated Nano recovery connection')
    state=decode_recovery_state(session.request(Command.NANO4_RECOVERY_STATE),identity)
    if state.get('active_recovery_build_id',state['recovery_build_id']) not in ('0'*64,identity['build_id']):
        raise ValueError('Executing Nano recovery build differs from its installed binding')
    return state


def recovery_namespace_state(session,identity):
    """Read retained OPEN diagnostics; never initiate an inventory or write."""
    import struct
    if (identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='boot' or
            not getattr(session.transport,'native_recovery',False)):
        raise ValueError('Select the dedicated Nano recovery connection')
    device=getattr(session.transport,'device',None)
    if device is None or not callable(getattr(device,'control',None)):
        raise ValueError('Nano recovery diagnostic transport is unavailable')
    raw=device.control(0xc0,0xbb,index=2,length=64,timeout_ms=500)
    if not isinstance(raw,bytes) or len(raw)!=64 or raw[:8]!=b'LNN4RC03':
        raise ValueError('Invalid Nano namespace diagnostics')
    values=struct.unpack_from('<14I',raw,8)
    phase,error,stage,step,epoch,capacity,*tail=values
    if (phase>5 or stage>3 or step>512 or capacity>126 or
            any(free>capacity for free in tail[:3]) or any(flag>1 for flag in tail[-2:])):
        raise ValueError('Invalid Nano namespace diagnostic bounds')
    names=('phase','error','stage','step','scan_epoch','capacity','free_pages_0','free_pages_1',
           'free_pages_2','map_error','context_error','root_error','unsafe','failed')
    return dict(format='linnet-n58-namespace-diagnostics-v1',build_id=identity['build_id'],
                diagnostic_only=True,write_authority=False,**dict(zip(names,values)))



def decode_recovery_media_failure(raw, identity, current):
    """Decode a retained CPU substate; this grants no storage operation."""
    import struct
    if (identity.get('target_id') != 'nano4g-n58s' or identity.get('image_kind') != 'boot' or
            not isinstance(raw, bytes) or len(raw) != 64 or raw[:8] != b'LNN4RC04'):
        raise ValueError('Invalid Nano recovery media-failure report')
    values = struct.unpack_from('<14I', raw, 8)
    if not any(values):
        return dict(captured=False, diagnostic_only=True, write_authority=False)
    version, phase, error, epoch, publication, publication_error, failed_phase, member, index, parts, verified, flags, reclaim, reclaim_error = values
    if (version != 1 or phase not in (7, 36, 37, 39) or error != 46 or
            not 0 < epoch < 0xffffffff or epoch != current['source_epoch'] or
            current['phase'] != 8 or current['error'] != error or
            not current['root_selected'] or current.get('active_recovery_build_id',current['recovery_build_id']) != identity['build_id'] or
            flags & ~8191 or verified & ~7 or
            publication > 7 or failed_phase > 7 or reclaim > 7 or
            parts > 64 or member > 3 or index > 64):
        raise ValueError('Nano media-failure substate or current lifetime differs')
    stage = ('publication-begin' if phase == 7 else 'media-open' if phase == 39 else
             'publication-step' if publication_error or publication == 7 else
             'reclaim-begin' if flags & 2 and not flags & 512 else
             'warm-media-open' if flags & 512 else 'unclassified')
    return dict(format='linnet-n58-recovery-media-failure-v1',captured=True,
        build_id=identity['build_id'],installation_id=current['installation_id'],
        root_sha256=current['root_sha256'],source_epoch=epoch,original_phase=phase,error=error,
        failure_stage=stage,publication_phase=publication,publication_error=publication_error,
        publication_failed_phase=failed_phase,member=member,index=index,parts=parts,
        verified_leases=verified,flags=flags,reclaim_phase=reclaim,reclaim_error=reclaim_error,
        diagnostic_only=True,write_authority=False)


def recovery_media_failure_state(session, identity, *, expected=None):
    """Read a terminal failure in the same Recovery lifetime as the caller."""
    from .nano4_native_usb import _recovery_state
    before = recovery_state(session, identity)
    binding = ('installation_id', 'root_sha256', 'root_generation', 'source_epoch', 'phase', 'error')
    if expected is not None and any(before[key] != expected[key] for key in binding):
        raise ValueError('Nano recovery changed before media-failure observation')
    if before['phase'] != 8 or before['error'] != 46 or not before['root_selected']:
        return None
    device = getattr(session.transport, 'device', None)
    if device is None or not callable(getattr(device, 'control', None)):
        raise ValueError('Nano recovery diagnostic transport is unavailable')
    status = device.control(0xc0, 0xbb, length=64, timeout_ms=500)
    caps = device.control(0xc0, 0xbb, index=1, length=64, timeout_ms=500)
    current = _recovery_state(status, caps)
    if not current.get('capabilities', {}).get('media_failure_diagnostics', False):
        return None
    if any(current[key] != before[key] for key in ('phase', 'error', 'source_epoch')):
        raise ValueError('Nano recovery changed before reading its media-failure report')
    raw = device.control(0xc0, 0xbb, index=3, length=64, timeout_ms=500)
    result = decode_recovery_media_failure(raw, identity, before)
    after = recovery_state(session, identity)
    if any(before[key] != after[key] for key in binding):
        raise ValueError('Nano recovery changed during media-failure observation')
    return result


def recovery_media_failure_diagnostics(session, identity, native):
    """Preserve the original storage fault when its optional report is unavailable."""
    if (identity.get('image_kind') != 'boot' or native.get('phase') != 8 or
            native.get('error') != 46 or not native.get('root_selected')):
        return {}
    try:
        report = recovery_media_failure_state(session, identity, expected=native)
    except (OSError, RuntimeError, ValueError):
        return dict(media_failure_unavailable='The recovery report could not be verified.')
    if report is None:
        return dict(media_failure_unavailable='This recovery build does not offer a media failure report.')
    if not report['captured']:
        return dict(media_failure_unavailable='Recovery has no saved details for this failure.')
    return dict(media_failure=report)


def decode_recovery_job(raw,identity,*,expected=None):
    import struct,zlib
    if (not isinstance(raw,bytes) or len(raw)!=512 or raw[:8]!=b'LNN4RRP1' or
            struct.unpack_from('<2I',raw,8)!=(1,512) or any(raw[24:32]) or any(raw[392:508]) or
            zlib.crc32(raw[:508])!=struct.unpack_from('<I',raw,508)[0]):
        raise ValueError('Invalid Nano recovery job response')
    state,hold=struct.unpack_from('<2I',raw,16)
    if state>6 or hold>1:
        raise ValueError('Invalid Nano recovery job state')
    current=decode_recovery_state(raw[32:288],identity)
    slot,length=struct.unpack_from('<2I',raw,288)
    digest,build,before=(raw[n:n+32].hex() for n in (296,328,360))
    nonempty=lambda value:value not in ('0'*64,'f'*64)
    image=None
    if slot!=255:
        if slot>1 or not 192<=length<=0x400000 or not nonempty(digest) or not nonempty(build):
            raise ValueError('Invalid Nano recovery staged-image identity')
        image=dict(slot=slot,bytes=length,build_id=build,image_sha256=digest)
    elif length or digest!='0'*64 or build!='0'*64:
        raise ValueError('Unexpected Nano recovery staged-image fields')
    if ((state in (0,1) and (image is not None or before!='0'*64)) or
            (state in (2,3) and (image is not None or not nonempty(before))) or
            (state in (4,5) and (image is None or not nonempty(before)))):
        raise ValueError('Nano recovery job ownership and staged image disagree')
    if state in (2,3) and current['root_selected'] and current['root_sha256']!=before:
        raise ValueError('Nano recovery preparation changed its claimed Root')
    if state==3 and (not current['root_selected'] or not current['mirrors_pristine'] or
            not current['native_recovered'] or current['unsafe'] or current['ownership']!=3 or
            current['phase']!=37 or current['error'] or current['attempt_pending']):
        raise ValueError('Nano recovery staging lacks its exact native media owner')
    if state==5 and (not current['root_selected'] or not current['mirrors_pristine'] or
            not current['native_recovered'] or current['unsafe'] or current['ownership']!=3 or
            current['phase']!=7 or current['error'] or current['attempt_pending'] or
            current['candidate_slot']!=slot or current['slot_bytes'][slot]!=length or
            current['root_sha256']==before):
        raise ValueError('Nano recovery lacks an independently recovered OFFER')
    if expected is not None and state in (4,5) and (not isinstance(expected,dict) or
            image!={name:expected[name] for name in ('slot','bytes','build_id','image_sha256')} or
            before!=expected['root_sha256'] or current['installation_id']!=expected['installation_id']):
        raise ValueError('Nano recovery job differs from the accepted image and installation')
    return dict(state=state,state_name=('not-held','waiting','preparing','staging-ready','writing','offered','failed')[state],
        hold_locked=bool(hold),storage=current,image=image,claimed_root_sha256=before,
        requires_restart=state==5,can_restart=state==5 and not hold,
        startup_confirmed=False,installation_complete=False,hardware_qualified=False)


def recovery_job_state(session,identity,*,expected=None):
    from .protocol import Command
    if not getattr(session.transport,'native_recovery',False):
        raise ValueError('Select the dedicated Nano recovery connection')
    state=decode_recovery_job(session.request(Command.NANO4_RECOVERY_JOB),identity,expected=expected)
    storage=state['storage']
    if storage.get('active_recovery_build_id',storage['recovery_build_id']) not in ('0'*64,identity['build_id']):
        raise ValueError('Nano repair observation belongs to another recovery build')
    return state


def observe_recovery(session, identity, *, port, deadline, expected=None,
                     progress=lambda message: None):
    """Reconnect only a read-only job observation; never repeat a mutation.

    The caller receives the replacement session and owns its close. Every new
    endpoint must match the complete recovery identity before another query.
    """
    from .campaign import connect
    from .session import AmbiguousCommand
    fields=('target_id','image_kind','profile','build_id','generation','image_sha256')
    while time.monotonic()<deadline:
        session.timeout=max(session.timeout,15)
        try:
            return session,recovery_job_state(session,identity,expected=expected)
        except (AmbiguousCommand,OSError,TimeoutError):
            session.close()
            progress('Reconnecting to inspect Nano recovery. Accepted work is not repeated.')
        session=None
        while time.monotonic()<deadline:
            try:
                fresh,_,observed=connect(port=port,deadline_seconds=min(5,max(.1,deadline-time.monotonic())))
            except (OSError,TimeoutError):
                continue
            if (not getattr(fresh.transport,'native_recovery',False) or
                    any(observed[key]!=identity[key] for key in fields)):
                fresh.close()
                raise ValueError('Nano recovery changed while reconnecting its observer')
            session=fresh
            break
        if session is None:
            raise TimeoutError('Nano recovery observation deadline expired while reconnecting')
    session.close()
    raise TimeoutError('Nano recovery observation deadline expired')


class NativeUpdateInterrupted(RuntimeError):
    def __init__(self,diagnostics):
        self.diagnostics=diagnostics
        super().__init__('The Nano entered recovery during its update. Accepted work has not been repeated; inspect the saved update.')


def observe_native_update(session,identity,*,port,deadline,expected,before,progress=lambda message:None,
                          native_recovery_handler=None):
    """Reconnect an update-state read, preserving the exact running owner.

    A caller may preserve a freshly matched recovery through its handler.
    Neither the accepted update nor its restart is replayed here.
    """
    from .campaign import connect
    from .session import AmbiguousCommand
    fields=('target_id','image_kind','profile','build_id','generation','image_sha256')
    while time.monotonic()<deadline:
        session.timeout=max(session.timeout,15)
        try:return session,native_update_state(session,identity,expected=expected)
        except (AmbiguousCommand,OSError,TimeoutError):
            session.close()
            progress('Reconnecting to inspect the native update. Accepted work is not repeated.')
        session=None
        while time.monotonic()<deadline:
            try:fresh,_,observed=connect(port=port,deadline_seconds=min(5,max(.1,deadline-time.monotonic())))
            except (OSError,TimeoutError,RuntimeError):continue
            if getattr(fresh.transport,'native_recovery',False):
                try:
                    if observed['target_id']!='nano4g-n58s' or observed['build_id']!=before['recovery_build']:
                        raise ValueError('The native update reconnected to another recovery image')
                    live=recovery_state(fresh,observed)
                    if live['root_selected'] and (live['installation_id']!=before['installation_id'] or live['recovery_sha256']!=before['recovery_sha256']):
                        raise ValueError('Native update recovery belongs to another installation')
                    if native_recovery_handler is not None:
                        native_recovery_handler(fresh,observed,live)
                    raise NativeUpdateInterrupted(dict(identity=observed,recovery=live,automatic_mutation_replay=False))
                finally:fresh.close()
            if not getattr(fresh.transport,'native_storage',False) or any(observed[k]!=identity[k] for k in fields):
                fresh.close();raise ValueError('The native update runtime changed while reconnecting its observer')
            session=fresh;break
        if session is None:raise TimeoutError('Native update observation expired while reconnecting; no command was replayed')
    session.close();raise TimeoutError('Native update observation expired; no command was replayed')


def select_recovery(session, identity):
    """Latch the dedicated kernel before automatic slot entry, without writes."""
    from .protocol import Command
    from .identity import decode
    if (not getattr(session.transport,'native_recovery',False) or
            identity.get('target_id')!='nano4g-n58s' or identity.get('image_kind')!='boot'):
        raise ValueError('Select the dedicated Nano recovery kernel')
    current=decode(session.hello())
    if any(current[key]!=identity[key] for key in ('target_id','image_kind','build_id','generation')):
        raise ValueError('Nano recovery changed before selection')
    expected=bytes.fromhex(identity['build_id'])
    if session.request(Command.NANO4_RECOVERY_SELECT,expected)!=expected:
        raise ValueError('Unexpected Nano recovery selection acknowledgement')
    return dict(recovery_selected=True,build_id=identity['build_id'],persistent_writes=False)


def claim_recovery(session,*,expected_root_sha256,expected_installation_id):
    """One-shot native lease request; save host uncertainty before calling."""
    from .identity import decode
    from .protocol import Command
    identity=decode(session.hello())
    job=recovery_job_state(session,identity)
    before=job['storage']
    if (job['state']!=1 or not before['root_selected'] or not before['mirrors_pristine'] or
            not before['native_recovered'] or before['unsafe'] or before['ownership']!=3 or
            before['phase']!=7 or before['error'] or before['attempt_pending'] or
            before['root_sha256']!=expected_root_sha256 or before['installation_id']!=expected_installation_id):
        raise ValueError('Nano recovery is not ready for this exact installation claim')
    request=bytes.fromhex(before['root_sha256'])
    if session.request(Command.NANO4_RECOVERY_CLAIM,request)!=request:
        raise ValueError('Unexpected Nano recovery claim acknowledgement; inspect without replay')
    return dict(identity=identity,storage=before,claimed_root_sha256=before['root_sha256'],
        installation_id=before['installation_id'],hardware_qualified=False)


def begin_recovery_install(session,image,expected_sha256,*,expected_root_sha256,expected_installation_id,progress=None):
    """Stage a native OS, then submit exactly once to the recovery owner."""
    import struct,hashlib
    from .identity import decode
    from .protocol import Command
    from tools.studio.nano4_native_update import _image
    info=_image(image)
    if hashlib.sha256(image).hexdigest()!=expected_sha256:
        raise ValueError('Nano recovery image differs from the selected package')
    identity=decode(session.hello())
    job=recovery_job_state(session,identity)
    before=job['storage']
    if (job['state']!=3 or job['claimed_root_sha256']!=expected_root_sha256 or
            before['installation_id']!=expected_installation_id):
        raise ValueError('Nano recovery does not own this staged-image lifetime')
    transfer=(session._upload_unchecked(image,progress=progress) if progress is not None
              else session._upload_unchecked(image))
    checked=recovery_job_state(session,identity)
    if (checked['state']!=3 or checked['claimed_root_sha256']!=expected_root_sha256 or
            checked['storage']['installation_id']!=expected_installation_id):
        raise ValueError('Nano recovery ownership changed during RAM upload')
    request=struct.pack('<I',len(image))+bytes.fromhex(expected_root_sha256)+bytes.fromhex(expected_sha256)
    if session.request(Command.NANO4_RECOVERY_INSTALL,request)!=request:
        raise ValueError('Unexpected Nano recovery install acknowledgement; inspect without replay')
    slot=(before['confirmed_slot']^1) if before['confirmed_slot']<2 else 0
    return dict(slot=slot,bytes=len(image),build_id=info['build_id'],image_sha256=expected_sha256,
        root_sha256=expected_root_sha256,installation_id=expected_installation_id,
        previous_boot_generation=before['boot_generation'],identity=identity,transfer=transfer,
        startup_confirmed=False,hardware_qualified=False)


class NativeTransport:
    @staticmethod
    def discover():
        if os.name != 'nt':
            return []
        result=[]
        for row in interfaces(pids=(0x1225,)):
            try:
                with AppleDFU(row['path'],pids=(0x1225,)) as device:
                    descriptor=device.control(0x80,6,value=0x100,length=18,timeout_ms=1000)
                    if len(descriptor)!=18 or descriptor[8:14] not in (bytes.fromhex('ac0525120213'),bytes.fromhex('ac0525120313'),bytes.fromhex('ac0525120413')) or descriptor[16]:
                        continue
            except (OSError,RuntimeError,ValueError):
                continue
            result.append(dict(port='apple:' + row['path'], path=row['path'],
                     description='Linnet Nano native Link', serial_number=None,
                     location=row['path'], vid=row['vid'], pid=row['pid'],
                     transport='nano4-native',native_storage=descriptor[12:14]==bytes.fromhex('0313'),
                     native_recovery=descriptor[12:14]==bytes.fromhex('0413')))
        return result

    def __init__(self, port):
        if not isinstance(port,str) or not port.startswith('apple:'):
            raise ValueError('Select a freshly discovered Nano Link endpoint')
        self.port=port
        self.pending=b''
        self.device=AppleDFU(port[6:],pids=(0x1225,))
        try:
            descriptor=self.device.control(0x80,6,value=0x100,length=18,timeout_ms=1000)
            if len(descriptor)!=18 or descriptor[8:14] not in (bytes.fromhex('ac0525120213'),bytes.fromhex('ac0525120313'),bytes.fromhex('ac0525120413')) or descriptor[16]:
                raise ValueError('This Nano is not running native Linnet Link')
            self.native_storage=descriptor[12:14]==bytes.fromhex('0313')
            self.native_recovery=descriptor[12:14]==bytes.fromhex('0413')
            self.device.control(0x40,0xe0,value=0x4c4e,length=0,timeout_ms=1000)
        except BaseException:
            self.device.close()
            raise

    def read(self,size,timeout):
        if size<=0:return b''
        if self.pending:
            data,self.pending=self.pending[:size],self.pending[size:]
            return data
        deadline=time.monotonic()+max(0,timeout)
        while time.monotonic()<deadline:
            remaining=deadline-time.monotonic()
            packet=self.device.control(0xc0,0xe2,value=0x4c4e,length=64,
                                     timeout_ms=min(10000,max(1,int(remaining*1000))))
            count=int.from_bytes(packet[:2],'little')
            if len(packet)!=64 or count>62 or any(packet[2+count:]):
                raise ValueError('Invalid native Link packet envelope')
            data=packet[2:2+count]
            if data:
                self.pending=data[size:]
                return data[:size]
            time.sleep(min(.001,max(0,deadline-time.monotonic())))
        return b''

    def write(self,data,timeout):
        if self.native_storage and len(data)>1024:
            return self.device.write_setup_words(data,timeout)
        deadline=time.monotonic()+timeout
        # Use the monitor's qualified SETUP-word path. Each packet carries
        # 1..4 exact stream bytes, with no OUT-data DMA or padding in Link.
        for offset in range(0,len(data),4):
            remaining=deadline-time.monotonic()
            if remaining<=0:raise TimeoutError('Native Link write deadline expired')
            chunk=data[offset:offset+4];word=int.from_bytes(chunk,'little')
            self.device.control(0x40,0xe3+len(chunk),value=word&0xffff,index=word>>16,
                                timeout_ms=min(10000,max(1,int(remaining*1000))))

    def verify_image_source(self,image,image_path,identity):
        # Explicit build receipts bind generic family images to their exact
        # bytes. No unit serial or attached-device geometry enters the build.
        import hashlib,json
        from tools.inspect.image import inspect
        if self.native_storage:
            raise ValueError('The native storage OS requires a Root-aware update instead of a direct RAM upload')
        path=Path(image_path) if image_path is not None else None
        if (path is None or path.is_symlink() or not path.is_file() or
                not 132<=len(image)<=0x400000 or path.stat().st_size!=len(image) or path.read_bytes()!=image):
            raise ValueError('Native Link requires the exact built image file')
        manifest=path.with_suffix('.json')
        if manifest.is_symlink() or not manifest.is_file() or not 1<=manifest.stat().st_size<=8*1024*1024:
            raise ValueError('Native Link requires its build receipt')
        report=json.loads(manifest.read_text(encoding='utf-8'))
        if report.get('native_storage_candidate') is True:
            raise ValueError('Native storage OS requires a Root-selected boot; direct RAM boot is unavailable')
        observed=inspect(image)
        if (report.get('bringup_only') is not True or report.get('native_link_candidate') is not True or
                report.get('target_id')!='nano4g-n58s' or identity['target_id']!='nano4g-n58s' or
                observed['target_id']!='nano4g-n58s' or observed['profile']!='release' or
                report.get('build_id')!=observed['build_id'] or
                report.get('native_link_image_sha256')!=hashlib.sha256(image).hexdigest()):
            raise ValueError('Native Link image receipt or family mismatch')

    def close(self):
        self.device.close()


def return_to_monitor(directory,output,*,port=None,expected_identity=None):
    """Compiler-free recovery from Link to one exact prepared SRAM source.

    The running RAM build can differ from the installed package. Its source
    certificate must still match that package's exact bound bytes, followed by
    the complete native cleanup receipt and a fresh source nonce handshake.
    No flash command is sent and an ambiguous recovery command is never replayed.
    """
    import json,struct,zlib
    from .session import Session
    from .identity import decode
    from .nano4_monitor import _artifacts,_output,connect as monitor_connect
    from .nano4_native_os import _read
    from .nano4_native_usb import _memory_policy

    source,code=_artifacts(directory)
    destination=_output(output)
    if destination.exists():raise ValueError('Choose a new Link recovery receipt')
    if port is None:
        endpoints=NativeTransport.discover()
        if len(endpoints)!=1:raise RuntimeError('Select exactly one running Nano Link connection')
        port=endpoints[0]['port']
    result=dict(format='linnet-n58-native-kernel-return-v1',phase='selected',
                source_build_id=source['build_id'],persistent_writes=False,transport='standard-linnet-link')
    def save():destination.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    save()
    try:
        with_session=Session(NativeTransport(port),timeout=5)
        try:
            identity=decode(with_session.hello())
            if identity['target_id']!='nano4g-n58s' or identity['image_kind']!='os' or not identity['capabilities']&16:
                raise ValueError('The selected Nano cannot return to its preserved recovery source')
            if expected_identity and any(identity[key]!=expected_identity[key] for key in
                    ('target_id','profile','image_kind','build_id','image_sha256','generation')):
                raise ValueError('The running software changed; refresh before recovery')
            result.update(build_id=identity['build_id'],identity=identity)
            device=with_session.transport.device
            hello=device.control(0xc0,0xa0,length=64)
            if hello[:8]!=b'LNN4OS01' or hello[8:40].hex()!=identity['build_id']:
                raise ValueError('Native and Link identities differ')
            policy=_memory_policy(struct.unpack_from('<I',hello,48)[0],device.control(0xc0,0xac,length=64))
            if not policy or policy['mode']!='identity-mmu-dcache':raise ValueError('Native memory policy is not verified')
            baseline=policy['baseline']
            certificate=list(struct.unpack_from('<14I',device.control(0xc0,0xaa,length=64),8))
            expected=[0x31524e4c,0x22000050,len(code),zlib.crc32(code),zlib.crc32(code)]
            if certificate[:5]!=expected or certificate[5:7]!=[0,0] or certificate[13]:
                raise ValueError('Preserved recovery source differs from the selected preparation')
            result.update(return_certificate=certificate,phase='return-requested');save()
            with_session.reboot('recovery')
        finally:with_session.close()
        deadline=time.monotonic()+15
        while True:
            try:device,observed=monitor_connect(source['build_id']);break
            except (OSError,RuntimeError,ValueError):
                if time.monotonic()>=deadline:raise
                time.sleep(.2)
        with device:
            raw=_read(device,0x78,0x01fff100,64)+_read(device,0x78,0x01fff140,64)
            memory=list(struct.unpack('<14I',_read(device,0x78,0x01fff180,56)))
        saved=list(struct.unpack('<32I',raw))
        result.update(source_identity=observed,retained_handoff=saved,returned_memory_policy=memory)
        if (saved[:4]!=expected[:4] or saved[4:12]!=list(struct.unpack('<8I',bytes.fromhex(source['build_id']))) or
                saved[12]!=1 or any(saved[13:16]) or saved[16:23]!=[0x32524e4c,10,0,expected[3],expected[3],0,0] or
                any(saved[23:29]) or saved[29:32]!=[0x2f,baseline,1] or
                memory[:3]!=[0,0,baseline] or memory[4:7]!=memory[10:13] or memory[8:10]!=[0x08700000,16384]):
            raise RuntimeError('Native recovery cleanup or memory restoration is incomplete')
        result.update(phase='native-return-verified',returned_cache_control=f'{baseline:08x}')
        return result
    except Exception as error:
        result.update(phase='failed',error_type=type(error).__name__,error=str(error));raise
    finally:save()
