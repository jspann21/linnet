"""Prebuilt recovery candidate with compiler-free consumption; no device I/O.

The LNOS member has the standard immutable-R image grammar. Its enclosing
private package explicitly carries no installation or persistent-write grant.
INS2 and a guarded loader must bind its exact full-image hash independently.
"""
import hashlib
import json
from pathlib import Path
import stat

from tools.inspect.image import inspect, pack

FORMAT = 'linnet-n58-private-recovery-candidate-v1'
WRITER_FORMAT = 'linnet-n58-private-recovery-candidate-v2'
KEYS = frozenset({'format', 'target_id', 'role', 'development_only',
    'installation_authorized', 'write_authority', 'build_id', 'bytes', 'sha256',
    'readonly_code_bytes', 'readonly_code_sha256', 'instruction_cache_policy', 'workspace_bytes'})
WRITER_KEYS = KEYS | {'native_write_candidate', 'native_boot_candidate', 'hardware_qualified'}


def _read(path, maximum, *, allow_empty=False):
    path = Path(path)
    before = path.lstat()
    if (not stat.S_ISREG(before.st_mode) or path.is_symlink() or
            getattr(before, 'st_file_attributes', 0) & 0x400 or not (0 if allow_empty else 1) <= before.st_size <= maximum):
        raise ValueError('Invalid recovery package file')
    with path.open('rb') as source:
        data = source.read(maximum + 1)
    after = path.lstat()
    if ((before.st_size, before.st_mtime_ns, before.st_ino) !=
            (after.st_size, after.st_mtime_ns, after.st_ino) or len(data) != before.st_size):
        raise ValueError('Recovery package changed while reading')
    return data


def validate(report, image):
    if not isinstance(report, dict):
        raise ValueError('Invalid private recovery manifest')
    writer = report.get('format') == WRITER_FORMAT
    if (set(report) != (WRITER_KEYS if writer else KEYS) or
            report['format'] != (WRITER_FORMAT if writer else FORMAT) or
            report['target_id'] != 'nano4g-n58s' or report['role'] != 'recovery-only' or
            report['development_only'] is not True or report['installation_authorized'] is not False or
            report['write_authority'] is not False or
            report['instruction_cache_policy'] != 'owned-identity-mmu-dcache' or
            type(report['workspace_bytes']) is not int or not 4096 <= report['workspace_bytes'] <= 0x100000 or
            type(report['bytes']) is not int or not 132 <= report['bytes'] <= 0x100080 or
            not isinstance(image, bytes) or len(image) != report['bytes'] or
            hashlib.sha256(image).hexdigest() != report['sha256']):
        raise ValueError('Invalid private recovery package policy or image hash')
    if writer and (report['native_write_candidate'] is not True or
            type(report['native_boot_candidate']) is not bool or report['hardware_qualified'] is not False):
        raise ValueError('Invalid private native writer candidate policy')
    info = inspect(image)
    from tools.studio.nano4_initial_quarantine import admission_mode, require_portable_image
    require_portable_image(image)
    admission_mode(image)
    extent = report['readonly_code_bytes']
    if (info['target_id'] != 'nano4g-n58s' or info['profile'] != 'release' or
            info['load_address'] != 0x08000000 or info['entry_address'] != 0x08000000 or
            info['payload_bytes'] > 0x100000 or info['build_id'] != report['build_id'] or
            type(extent) is not int or not 64 <= extent <= info['payload_bytes'] or
            hashlib.sha256(image[128:128+extent]).hexdigest() != report['readonly_code_sha256']):
        raise ValueError('Recovery image identity differs from the selected candidate')
    return info


def package(build_report, output, *, writable_candidate=False):
    from tools.link.nano4_native_os import _image
    from tools.link.nano4_monitor import _output
    source, payload, extent = _image(build_report)
    if type(writable_candidate) is not bool:
        raise ValueError('Select an explicit private recovery candidate role')
    if (source['kind'] != 'boot' or source.get('native_recovery_candidate') is not True or
            source.get('native_usb_role') != 'recovery-candidate' or
            source.get('recovery_write_authority') is not writable_candidate or len(payload) > 0x100000):
        raise ValueError('Expected the exact selected native recovery Boot candidate role')
    image = pack(payload, 'release', source['build_id'], 0x08000000, 0x08000000, 'nano4g-n58s')
    report = dict(format=WRITER_FORMAT if writable_candidate else FORMAT,
        target_id='nano4g-n58s', role='recovery-only', development_only=True,
        installation_authorized=False, write_authority=False, build_id=source['build_id'], bytes=len(image),
        sha256=hashlib.sha256(image).hexdigest(), readonly_code_bytes=extent,
        readonly_code_sha256=hashlib.sha256(payload[:extent]).hexdigest(),
        instruction_cache_policy=source['instruction_cache_policy'],
        workspace_bytes=source['memory']['static_budget']['recovery']['linked_section_bytes'])
    if writable_candidate:
        standalone = source.get('native_standalone_boot_candidate')
        if type(standalone) is not bool:
            raise ValueError('Native writer build must declare its standalone boot role')
        report.update(native_write_candidate=True, native_boot_candidate=standalone,
                      hardware_qualified=False)
    validate(report, image)
    root = _output(output);root.mkdir(exist_ok=False)
    (root/'RECOVERY.LOS').write_bytes(image)
    (root/'image.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf-8')
    return report


def load(directory):
    # This path never imports a compiler, source report or checkout-local build.
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:raise ValueError('Duplicate recovery manifest key')
            result[key] = value
        return result
    root = Path(directory)
    if root.is_symlink() or getattr(root.lstat(), 'st_file_attributes', 0) & 0x400:
        raise ValueError('Recovery package must be a real directory')
    report = json.loads(_read(root/'image.json', 65536), object_pairs_hook=pairs,
                        parse_constant=lambda value: (_ for _ in ()).throw(ValueError('Invalid JSON number')))
    image = _read(root/'RECOVERY.LOS', 0x100080)
    validate(report, image)
    return report, image


def stage_on_apple(directory,settings,identity,output):
    """Private Windows file preparation, never flash or ordinary installation.

    Uses the existing recovery LNOS and STAT files. Each predecessor is backed
    up on the host before a blank settings record can be replaced. Different
    nonempty settings or an existing different immutable R are refused. A
    durable host plan pins the inputs and predecessors across reconnects;
    device paths always come from fresh discovery, never a saved drive letter.
    Complete file readback still does not authorize boot-spare reuse.
    """
    import os
    import hashlib
    import struct
    import zlib
    from tools.content.media_volume import refresh
    from tools.content.guard import guard_volume,guarded_path
    from tools.content.publish import _exclusive
    from tools.link.nano4_monitor import _output
    from tools.studio.installer import _save
    from tools.studio.storage import record as encode_record
    report,image=load(directory)
    names=('STATE0.BIN','STATE1.BIN','RECOVERY.LOS')
    if not isinstance(settings,dict) or set(settings)!=set(names[:2]):
        raise ValueError('Select exactly the two existing settings records')
    generations=[]
    for name in names[:2]:
        data=settings[name]
        if not isinstance(data,bytes) or len(data)!=512:raise ValueError('Invalid settings record extent')
        magic,reserved,generation,length=struct.unpack_from('<4sIII',data)
        payload=data[28:28+length]
        if (magic!=b'STAT' or reserved or not generation or length>480 or
                data!=encode_record(payload,generation) or len(payload)<36 or payload[:4]!=b'SETT' or
                int.from_bytes(payload[4:6],'little')!=len(payload)-36 or
                zlib.crc32(payload[:-4])!=int.from_bytes(payload[-4:],'little')):
            raise ValueError('Invalid canonical STAT/SETT settings record')
        flags=payload[14];capacity=int.from_bytes(payload[28:32],'little')
        if (payload[6]>7 or ((payload[7]>>1)&3)>2 or payload[7]>>6==1 or
                (payload[15]&15)>8 or payload[15]>>4>8 or (flags&7)>5 or
                ((flags>>5)&3)>2 or flags&128 or not 50<=capacity&65535<=10000 or
                (capacity&65535)%50 or ((capacity>>16)&7)>4 or capacity>>22):
            raise ValueError('Unsupported saved settings fields')
        generations.append(generation)
    if generations[0]==generations[1] and settings[names[0]]!=settings[names[1]]:
        raise ValueError('Conflicting settings records at one generation')
    desired={**settings,names[2]:image}
    inventory={name:dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest()) for name,data in desired.items()}
    identity=refresh(identity)
    if identity['target_id']!='nano4g-n58s' or identity.get('usb_vid_pid')!='05AC:1263':
        raise ValueError('Select the live Apple-mode Nano media volume')
    host=_output(output);host.mkdir(exist_ok=True)
    guarded_path(host,host.parent)
    journal=host/'publication.json';guarded_path(journal,host)
    # Transport numbering and drive letters may change on reconnect. The
    # independently refreshed physical disk/volume identity must stay exact.
    keys=('target_id','disk_serial','disk_unique_id','disk_bytes','partition_offset','partition_bytes',
          'sector_bytes','volume_unique_id','volume_serial','filesystem','usb_vid_pid')
    selected={key:identity[key] for key in keys}
    root=Path(identity['root']);system=root/'.LINNET'
    def guard():
        guard_volume(identity);guarded_path(system,root)
        if system.exists() and not system.is_dir():raise ValueError('Existing .LINNET is not a directory')
    with _exclusive(identity):
        guard()
        if journal.exists():
            state=json.loads(_read(journal,65536))
            if (state.get('format')!='linnet-n58-recovery-file-publication-v1' or
                    state.get('device')!=selected or state.get('files')!=inventory or
                    state.get('recovery_build_id')!=report['build_id'] or
                    any(state.get(key) is not False for key in
                        ('native_nand_writes','ordinary_installation','boot_spare_reuse_authorized')) or
                    not isinstance(state.get('verified'),list) or
                    any(name not in names for name in state['verified']) or
                    len(set(state['verified']))!=len(state['verified']) or
                    state.get('phase') not in ('predecessors-backed-up','recovery-and-settings-files-published-verified',
                        *('writing-'+name for name in names),*('verified-'+name for name in names))):
                raise ValueError('Saved recovery publication differs from the selected device or exact files')
        else:
            predecessors={}
            # Inventory/backup every predecessor before any device mutation.
            for name in names:
                path=system/name;guarded_path(path,root)
                if not path.exists():predecessors[name]=None;continue
                old=_read(path,0x100080 if name==names[2] else 512)
                if old!=desired[name]:
                    if name==names[2]:raise ValueError('Preserve the different existing immutable recovery image')
                    # Never replace a saved settings value from another owner.
                    if len(old)!=512 or (any(old) and old!=encode_record(b'',int.from_bytes(old[8:12],'little'))):
                        raise ValueError('Preserve the different nonempty existing settings record: '+name)
                backup=host/(name+'.before');guarded_path(backup,host)
                if backup.exists():
                    if _read(backup,0x100080)!=old:raise ValueError('Different predecessor backup already exists')
                else:
                    with backup.open('xb') as writer:writer.write(old);writer.flush();os.fsync(writer.fileno())
                if _read(backup,0x100080)!=old:raise OSError('Complete predecessor backup readback differs')
                predecessors[name]=dict(bytes=len(old),sha256=hashlib.sha256(old).hexdigest())
            state=dict(format='linnet-n58-recovery-file-publication-v1',phase='predecessors-backed-up',
                device=selected,files=inventory,predecessors=predecessors,recovery_build_id=report['build_id'],
                verified=[],native_nand_writes=False,ordinary_installation=False,boot_spare_reuse_authorized=False)
            _save(journal,state,replace=False,durable=True)
        # Revalidate all backups and current file states before a resume writes.
        if set(state.get('predecessors',{}))!=set(names):raise ValueError('Incomplete predecessor inventory')
        for name in names:
            old=state['predecessors'][name]
            if old is not None:
                data=_read(host/(name+'.before'),0x100080)
                if old!=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest()):
                    raise ValueError('Saved predecessor backup changed')
                if data!=desired[name] and (name==names[2] or len(data)!=512 or
                        (any(data) and data!=encode_record(b'',int.from_bytes(data[8:12],'little')))):
                    raise ValueError('Saved predecessor is not replaceable by this transaction')
            guard();path=system/name;temporary=system/(name+'.NEW')
            guarded_path(path,root);guarded_path(temporary,root)
            if path.exists():
                data=_read(path,0x100080)
                actual=dict(bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
                if actual not in (inventory[name],old):raise ValueError('Device file changed outside this transaction: '+name)
            elif old is not None:raise ValueError('The predecessor disappeared outside this transaction: '+name)
            if temporary.exists():
                staged=_read(temporary,0x100080,allow_empty=True)
                if staged!=desired[name] and (state.get('phase')!='writing-'+name or
                        not desired[name].startswith(staged)):
                    raise ValueError('Preserve a different staging file: '+temporary.name)
        guard();system.mkdir(exist_ok=True)
        for name in names:
            guard();path=system/name;temporary=system/(name+'.NEW');data=desired[name]
            if not path.exists() or _read(path,0x100080)!=data:
                state['phase']='writing-'+name;_save(journal,state,durable=True)
                if not temporary.exists():
                    with temporary.open('xb') as writer:writer.write(data);writer.flush();os.fsync(writer.fileno())
                else:
                    staged=_read(temporary,0x100080,allow_empty=True)
                    if not data.startswith(staged):raise ValueError('Staging file changed outside this transaction')
                    if len(staged)<len(data):
                        with temporary.open('r+b') as writer:
                            writer.seek(len(staged));writer.write(data[len(staged):]);writer.flush();os.fsync(writer.fileno())
                guard();guarded_path(path,root);guarded_path(temporary,root)
                if _read(temporary,0x100080)!=data:raise OSError('Complete staging readback differs')
                old=state['predecessors'][name]
                if path.exists():
                    current=_read(path,0x100080)
                    if dict(bytes=len(current),sha256=hashlib.sha256(current).hexdigest()) not in (old,inventory[name]):
                        raise ValueError('Predecessor changed before publication: '+name)
                elif old is not None:raise ValueError('Predecessor disappeared before publication: '+name)
                os.replace(temporary,path)
                with path.open('r+b') as writer:os.fsync(writer.fileno())
            guard()
            if _read(path,0x100080)!=data:raise OSError('Complete published file readback differs')
            if name not in state['verified']:state['verified'].append(name)
            state['phase']='verified-'+name;_save(journal,state,durable=True)
        identity=refresh(identity);guard()
        state.update(phase='recovery-and-settings-files-published-verified',verified=list(names))
        _save(journal,state,durable=True)
        return state
