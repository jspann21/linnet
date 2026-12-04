"""Bind only five compiler-identified hash tables in the initial primary owner.

The selected immutable package pins the executable bytes. These tables contain
Root member, predecessor and bound-image hashes; no instruction, NAND address,
controller status or executable extent is supplied by the binding operation.
Physical source/VFL/Root admission remains the native maintenance owner's job.
"""
import copy
import hashlib
import struct
import zlib
from pathlib import Path

from tools.studio import nano4_prebuilt as prebuilt
from tools.studio.nano4_binding import bind_first_stage

FORMAT='linnet-n58-initial-maintenance-template-v1'
FIELDS={'candidate_image_hash':32,'candidate_packed_hash':32,'candidate_block_hash':32,
    'guarded_previous_block_hash':32,'closed_root_frame_hashes':96}
KEYS={'format','target_id','bytes','sha256','code_sha256','prototype_installation_id','root_sha256','regions','stage_geometry'}
GEOMETRY=('bytes','packed_bytes','prefix_bytes','certificate_offset','certificate_bytes')


def _sha(data):return hashlib.sha256(data).hexdigest()


def _bound(files,installation):
    return bind_first_stage(prebuilt._json(files['loader/monitor.json']),files['loader/monitor.bin'],
        prebuilt._json(files['stage/image.json']),files['stage/monitor.img1'],files['stage/monitor.packed'],installation)


def _frames(root):
    result=[]
    for member in range(3):
        frame=bytearray(b'\xff'*1536);frame[:8]=b'LNN4JPG4'
        struct.pack_into('<4IQ',frame,8,4,1536,member,1024,1)
        frame[32:64]=hashlib.sha256(root).digest();frame[64:1088]=root[:1024]
        struct.pack_into('<I',frame,1532,zlib.crc32(frame[:1532]));result.append(bytes(frame))
    return result


def _root(files,bound,root):
    from tools.inspect.image import inspect
    from tools.link.nano4_recovery_installation import inspect as installation_info
    if not isinstance(root,bytes) or len(root)!=4096:raise ValueError('Expected complete canonical initial Root')
    report=bound['loader_report'];at=report['installation']['offset_in_monitor']
    installation=installation_info(bound['loader'][at:at+256]);image=files['os/OS0.LOS'];info=inspect(image)
    boot=bytearray(32);boot[:4]=b'BOOT';struct.pack_into('<I',boot,8,1);boot[16]=255;boot[17]=0
    struct.pack_into('<I',boot,28,zlib.crc32(boot[:28]))
    slots=struct.pack('<2I',len(image),0)+bytes.fromhex(info['build_id'])+bytes(32)+hashlib.sha256(image).digest()+bytes(32)
    semantic=hashlib.sha256(b'LNN4SEM4'+root[20:28]+root[32:368]+root[400:720]+root[724:740]+root[788:820]+root[852:1004]+root[1004:1016]).digest()
    if (root[:8]!=b'LNN4JRT4' or struct.unpack_from('<6I',root,8)!=(4,1024,1,0,0,4) or
            root[136:168]!=boot or root[168:304]!=slots or root[368:432]!=bytes(64) or
            root[304:336].hex()!=_sha(files['apple/boot.img1']) or root[336:368].hex()!=_sha(bound['image']) or
            struct.unpack_from('<9I',root,720)!=(0,0,3,len(files['apple/boot.img1']),len(bound['image']),1,0,0xffffffff,0) or
            root[788:820].hex()!=installation['installation_id'] or root[820:852]!=semantic or
            root[884:896]!=bytes(12) or struct.unpack_from('<2I',root,896)!=(1,1) or root[904:936]!=bytes(32) or
            struct.unpack_from('<I',root,936)[0]!=installation['recovery_bytes'] or
            root[940:972].hex()!=installation['recovery_build'] or root[972:1004].hex()!=installation['recovery_sha256'] or
            root[1004:1008]!=b'OWN1' or struct.unpack_from('<I',root,1008)[0]!=1 or
            struct.unpack_from('<I',root,1012)[0] not in (512,4096) or root[1016:1020]!=b'\xff'*4 or
            struct.unpack_from('<I',root,1020)[0]!=zlib.crc32(root[:1020]) or root[1024:]!=b'\xff'*3072):
        raise ValueError('Maintenance binding requires the exact initial CLOSED slot0 proposal')
    return installation,info


def _values(files,bound,root):
    return dict(candidate_image_hash=hashlib.sha256(bound['image']).digest(),
        candidate_packed_hash=hashlib.sha256(bound['packed']).digest(),
        candidate_block_hash=hashlib.sha256(bound['image'].ljust(128*1536,b'\0')).digest(),
        guarded_previous_block_hash=hashlib.sha256(files['previous/monitor.img1'].ljust(128*1536,b'\0')).digest(),
        closed_root_frame_hashes=b''.join(hashlib.sha256(frame).digest() for frame in _frames(root)))


def _code(template,code):
    if not isinstance(code,bytes) or not 32<=len(code)<=0xffb0:raise ValueError('Invalid primary maintenance extent')
    data=bytearray(code);regions=template.get('regions')
    if not isinstance(regions,list) or len(regions)!=len(FIELDS):raise ValueError('Invalid maintenance data region set')
    names=[];last=0
    for r in regions:
        if (not isinstance(r,dict) or set(r)!={'name','offset','bytes','original'} or r.get('name') not in FIELDS or
                type(r.get('offset')) is not int or type(r.get('bytes')) is not int or r['bytes']!=FIELDS[r['name']] or
                r['offset']<last or r['offset']>len(code)-r['bytes'] or r['offset']&3):
            raise ValueError('Invalid compiler-identified maintenance table bounds')
        original=bytes.fromhex(r['original'])
        if len(original)!=r['bytes']:raise ValueError('Invalid original maintenance table')
        data[r['offset']:r['offset']+r['bytes']]=bytes(r['bytes']);last=r['offset']+r['bytes'];names.append(r['name'])
    if set(names)!=set(FIELDS):raise ValueError('Duplicate or missing maintenance table')
    return _sha(data)


def validate(template,report,code,files,prototype_root):
    from tools.link.nano4_boot_install import _check_stage
    if (not isinstance(template,dict) or set(template)!=KEYS or template.get('format')!=FORMAT or
            template.get('target_id')!='nano4g-n58s' or type(template.get('bytes')) is not int or
            template['bytes']!=len(code) or template.get('sha256')!=_sha(code) or
            template.get('root_sha256')!=_sha(prototype_root) or _code(template,code)!=template.get('code_sha256')):
        raise ValueError('Invalid frozen initial maintenance template')
    installation=bytes.fromhex(template['prototype_installation_id']);bound=_bound(files,installation)
    _root(files,bound,prototype_root)
    if template.get('stage_geometry')!={name:bound['image_report'][name] for name in GEOMETRY}:
        raise ValueError('Maintenance template changes the immutable first-stage geometry')
    _check_stage(report,bound['loader_report'],bound['image_report'],bound['image'],bound['packed'])
    guarded=report.get('guarded_primary_replacement',{});root=report.get('closed_root_restore',{})
    if (report.get('format')!='linnet-n58-boot-install-v1' or report.get('target_id')!='nano4g-n58s' or
            report.get('entry_address')!=0x22000050 or report.get('bytes')!=len(code) or report.get('sha256')!=_sha(code) or
            report.get('persistent_write_commands') is not True or report.get('primary_bank_writes') is not True or
            report.get('boot_prefix_restore') is not True or root.get('ownership')!='initial-closed-proposed-slot0' or
            root.get('root_sha256')!=_sha(prototype_root) or root.get('namespace_cleanup') is not False or
            root.get('guarded_replacement')!=guarded or guarded.get('previous_image_sha256')!=_sha(files['previous/monitor.img1'])):
        raise ValueError('Initial maintenance role or predecessor differs from its selected package')
    values=_values(files,bound,prototype_root)
    for r in template['regions']:
        expected=values[r['name']]
        if bytes.fromhex(r['original'])!=expected or code[r['offset']:r['offset']+r['bytes']]!=expected or code.count(expected)!=1:
            raise ValueError('Compiler-identified data differs from the complete expected table')
    return bound


def bind(template,report,code,files,prototype_root,installation_id,root):
    """CPU-only binding; every instruction and non-table byte stays pinned."""
    validate(template,report,code,files,prototype_root)
    bound=_bound(files,installation_id);installation,info=_root(files,bound,root)
    values=_values(files,bound,root)
    from tools.link.nano4_apple_image import authenticate
    auth=authenticate(files['apple/boot.img1'])
    if not auth['apple_signature_verified'] or not auth['published_installer_hash_match']:raise ValueError('Authentic Apple predecessor is required')
    values['guarded_previous_block_hash']=hashlib.sha256(files['apple/boot.img1'].ljust(128*1536,b'\0')).digest()
    result=bytearray(code)
    for r in template['regions']:result[r['offset']:r['offset']+r['bytes']]=values[r['name']]
    result=bytes(result)
    if _code(template,result)!=template['code_sha256']:raise ValueError('Maintenance binding changed executable bytes')
    selected=copy.deepcopy(report);stage=bound['image_report']
    guarded=dict(previous_image_sha256=_sha(files['apple/boot.img1']),
        previous_logical_sha256=values['guarded_previous_block_hash'].hex(),descriptor_sha256=installation['sha256'],exact_bound_image=True)
    guarded['previous_role']='authenticated-Apple-after-rollback'
    selected.update(sha256=_sha(result),first_stage_sha256=stage['sha256'],packed_sha256=stage['packed_sha256'],
        first_stage_boot_block_sha256=stage['boot_block_logical_sha256'],guarded_primary_replacement=guarded)
    selected['closed_root_restore'].update(root_sha256=_sha(root),
        member_frame_sha256=[_sha(frame) for frame in _frames(root)],guarded_replacement=guarded,
        initial_os=dict(slot=0,bytes=len(files['os/OS0.LOS']),build_id=info['build_id'],sha256=_sha(files['os/OS0.LOS']),confirmed=False))
    selected['initial_maintenance_binding']=dict(format=FORMAT,template_sha256=template['sha256'],code_sha256=template['code_sha256'],
        installation_id=installation['installation_id'],root_sha256=_sha(root),persistent_write_authority=False)
    from tools.link.nano4_boot_install import _check_stage
    _check_stage(selected,bound['loader_report'],stage,bound['image'],bound['packed'])
    return selected,result


def create(directory,files,prototype_id,root,output):
    """Developer-only recipe producer from typed objects in the linked ARM ELF."""
    from tools.link.nano4_boot_install import _payload
    directory=Path(directory);report,code=_payload(directory);elf=(directory/'monitor.elf').read_bytes()
    if elf[:7]!=b'\x7fELF\x01\x01\x01' or struct.unpack_from('<H',elf,18)[0]!=40:raise ValueError('Expected ARM ELF32 little endian')
    offset=struct.unpack_from('<I',elf,32)[0];width,count=struct.unpack_from('<HH',elf,46)
    sections=[struct.unpack_from('<10I',elf,offset+n*width) for n in range(count)];objects={}
    for section in sections:
        if section[1]!=2:continue
        strings=sections[section[6]];names=elf[strings[4]:strings[4]+strings[5]]
        for at in range(section[4],section[4]+section[5],section[9]):
            name,value,length,info,other,index=struct.unpack_from('<IIIBBH',elf,at)
            name=names[name:].split(b'\0',1)[0].decode('ascii')
            if name not in FIELDS:continue
            if name in objects or info&15!=1 or length!=FIELDS[name] or index>=len(sections) or not sections[index][2]&2:
                raise ValueError('Maintenance hash field is not one unique allocated C data object')
            start=value-report['entry_address'];objects[name]=dict(name=name,offset=start,bytes=length,original=code[start:start+length].hex())
    if set(objects)!=set(FIELDS):raise ValueError('Linked maintenance owner lost a required immutable table')
    bound=_bound(files,prototype_id)
    template=dict(format=FORMAT,target_id='nano4g-n58s',bytes=len(code),sha256=_sha(code),code_sha256='',
        prototype_installation_id=prototype_id.hex(),root_sha256=_sha(root),regions=sorted(objects.values(),key=lambda r:r['offset']),
        stage_geometry={name:bound['image_report'][name] for name in GEOMETRY})
    template['code_sha256']=_code(template,code);validate(template,report,code,files,root)
    destination=Path(output);destination.mkdir(parents=True,exist_ok=False)
    for name,data in (('monitor.bin',code),('monitor.json',prebuilt._dump(report)),('template.json',prebuilt._dump(template)),('prototype-root.bin',root)):
        (destination/name).write_bytes(data)
    return template


def from_publication(preparation,publication,output):
    """Materialize the exact prebuilt owner only after native publication proof."""
    from tools.studio import nano4_native_initial_cache as initial,nano4_setup_cache as cache
    from tools.studio import nano4_native_install
    from tools.link import nano4_initial_root
    selected=initial.inputs(preparation);files=selected['files'];templates=selected['template_files']
    path=Path(publication);cache._guard(path);state=prebuilt._json(cache._read(path,65536))
    if (path.name!='publication.json' or state.get('format')!=nano4_native_install.FORMAT or
            state.get('phase')!='publication-verified' or state.get('publication_complete') is not True or
            state.get('installation_complete') is not False or
            state.get('package_sha256')!=selected['ready']['package_sha256'] or
            state.get('installation_id')!=selected['ready']['installation_id']):
        raise ValueError('Exact native initial publication must be verified before binding primary maintenance')
    root=cache._read(path.parent/'root.bin',4096)
    frames=tuple(cache._read(path.parent/f'member-{n}.bin',1536) for n in range(3))
    evidence=cache._read(path.parent/'evidence.bin',1024);hashes=cache._read(path.parent/'boot-hashes.bin',128)
    proof=nano4_initial_root.validate(root,frames,evidence,hashes,state['preparation_state'],
        nano4_native_install._binding(files),files['os/OS0.LOS'])
    if proof!=state['proposal']:raise ValueError('Complete published Root proof changed')
    recipe=prebuilt._json(templates['maintenance/initial/template.json'])
    report,code=bind(recipe,prebuilt._json(templates['maintenance/initial/monitor.json']),
        templates['maintenance/initial/monitor.bin'],templates,templates['maintenance/initial/prototype-root.bin'],
        bytes.fromhex(selected['ready']['installation_id']),root)
    destination=Path(output);cache._guard(destination);destination.mkdir(parents=True,exist_ok=True)
    cache._write_exact(destination/'monitor.bin',code);cache._write_exact(destination/'monitor.json',prebuilt._dump(report))
    return str(destination)
