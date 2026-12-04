"""Validate a native read-only commissioning plan; no device writes or leases."""
import hashlib
import struct
import zlib

from tools.studio.nano4_initial_quarantine import extract, decode
from tools.studio.nano4_initial_parameters import encode as encode_parameters

NAMES=('LIBRARY.PDB','OS0.LOS','OS1.LOS','RECOVERY.LOS','SCRATCH.BIN',
       'STARTUP.CFG','STATE0.BIN','STATE1.BIN','WORK.BIN')
BINDINGS=('policy','installation','proposal','admission','recovery_placement',
          'old_VFL','next_VFL','source_pages','ownership','spare_preimage',
          'files','boot_preimage','logical_source','initializer')


def _sha(data):
    return hashlib.sha256(data).digest()


def progress(wire):
    if not isinstance(wire,bytes) or len(wire)!=64 or wire[:8]!=b'LNN4IPR1':
        raise ValueError('Invalid native relocation-plan progress')
    v=struct.unpack_from('<14I',wire,8)
    if v[:5]==(1,64,1,0,0):
        # The first observer revision used a NOLOAD workspace and initialized
        # it after mounting. Until its native epoch exists, the progress tail
        # is unavailable. This permits observation of that accepted read-only
        # job without replaying Begin; it grants no storage operation.
        v=v[:5]+(0,)*9
    if (v[:2]!=(1,64) or v[2]>28 or v[3]>27 or v[5]>9 or
            v[6]>v[7] or v[7]>0x400000 or v[8]>9 or v[9]>1048576 or
            v[10]>10000000 or v[13]>1):
        raise ValueError('Invalid native relocation-plan progress state')
    return dict(zip(('version','bytes','phase','error','epoch','file_index','file_offset',
                     'file_bytes','plan_phase','plan_index','independent_reads','plan_error',
                     'last_status','unsafe'),v))


def validate(frame,successor,files,*,root,evidence,physical_hashes,placement,map_data,
             binding,os_image,preparation_build):
    """Bind all native artifacts to the exact observed proposal and code.

    Independent acquisitions, physical ownership and transport completion are
    performed by the authenticated native producer. This parser never turns a
    self-consistent frame, host record or cold intent into a write permission.
    """
    if (not isinstance(frame,bytes) or len(frame)!=1536 or frame[:8]!=b'LNN4WIT1' or
            struct.unpack_from('<6I',frame,8)!=(1,1536,0,512,2,0) or
            frame[576:1532]!=b'\xff'*956 or struct.unpack_from('<I',frame,1532)[0]!=zlib.crc32(frame[:1532]) or
            frame[32:64]!=_sha(frame[64:576])):
        raise ValueError('Invalid native read-only intent-plan frame')
    body=frame[64:576];w=struct.unpack_from('<16I',body)
    mode,blocks,physical,pages,parity,ce,vb,old,logical,closing,spare,old_row,next_row,slot,seed,prefix=w
    pool=spare-slot
    if (mode!=2 or blocks not in (4096,8192) or physical not in (4224,4314) or pages!=128 or
            parity not in (13,26) or 10+8*(512+parity)>physical or ce!=3 or
            not 0<vb==old<pool<blocks or blocks-pool>820 or not 0<spare<blocks or spare<=slot or
            logical>=pool-23 or not 0<closing<0xffffffff or not 2<=prefix<=126 or
            old_row<128 or old_row>=pool*128 or old_row%8 or next_row<128 or
            next_row>=pool*128 or next_row%128 or old_row//128==next_row//128 or
            seed<128 or seed>=200*128 or seed%128 or seed//128==next_row//128 or
            old in (old_row//128,next_row//128,seed//128) or
            spare in (old_row//128,next_row//128,seed//128)):
        raise ValueError('Unsupported native relocation-plan coordinates')
    hashes=[body[64+32*n:96+32*n] for n in range(14)]
    if any(value in (bytes(32),b'\xff'*32) for value in hashes):
        raise ValueError('Incomplete native relocation-plan binding')
    policy=extract(os_image)
    if policy is None:
        raise ValueError('Native relocation plan lacks its immutable suspect policy')
    target=decode(policy);descriptor=bytes.fromhex(binding['installation'])
    if len(descriptor)!=256 or (ce,vb,old)!=(target['ce'],target['virtual_block'],target['physical_block']):
        raise ValueError('Native relocation plan changed the fixed suspect')
    if (len(root)!=4096 or len(evidence)!=1024 or len(physical_hashes)!=128 or len(placement)!=352 or
            physical!=struct.unpack_from('<I',evidence,32)[0] or blocks!=struct.unpack_from('<I',evidence,28)[0] or
            prefix!=(binding['apple_bytes']+1535)//1536):
        raise ValueError('Native relocation plan geometry differs from admission')
    if (not isinstance(successor,bytes) or len(successor)!=4160 or successor[:8]!=b'LNN4VFP1' or
            struct.unpack_from('<2I',successor,8)!=(1,4160) or successor[4122:4124]!=bytes(2) or
            struct.unpack_from('<I',successor,4156)[0]!=zlib.crc32(successor[:4156]) or
            struct.unpack_from('<I',successor,4152)[0]!=zlib.crc32(successor[16:4152])):
        raise ValueError('Invalid prepared native VFL observation')
    data,metadata=successor[16:4112],successor[4112:4122]
    prepared=struct.unpack_from('<8I',successor,4124)
    if (prepared[2:7]!=(old_row,next_row,old,spare,1) or metadata[8:]!=b'\x00\x80' or
            metadata[:4]!=data[4:8] or struct.unpack_from('<I',data,0x6da)[0]!=0x10001 or
            not 0<struct.unpack_from('<I',data,0)[0]<0xffffffff or
            not 0<struct.unpack_from('<I',data,4)[0]<0xffffffff):
        raise ValueError('Prepared native VFL differs from the fixed plan')
    total=xor=0xaabbccdd
    for value in struct.unpack('<510I',data[:0x7f8]):
        total=(total+value)&0xffffffff;xor^=value
    active,used=struct.unpack_from('<2H',data,12)
    if (struct.unpack_from('<2I',data,0x7f8)!=(total,xor) or active>=4 or used!=8 or
            struct.unpack_from('<H',data,0x68e+2*active)[0]*128!=next_row or
            struct.unpack_from('<H',data,0x698)[0]!=pool or struct.unpack_from('<H',data,22)[0]!=slot+1 or
            struct.unpack_from('<H',data,0x26+2*slot)[0]!=vb or
            data[0x69a:0x6a0]!=evidence[64:70]):
        raise ValueError('Prepared native VFL counters, ring or controls differ')
    if (not isinstance(files,bytes) or len(files)!=512 or files[:8]!=b'LNN4FIP1' or
            struct.unpack_from('<2I',files,8)!=(1,512) or
            struct.unpack_from('<I',files,508)[0]!=zlib.crc32(files[:508]) or
            struct.unpack_from('<I',files,16)[0]!=struct.unpack_from('<I',evidence,16)[0] or
            not 0<struct.unpack_from('<I',files,20)[0]<0xffffffff or files[24:56]!=_sha(root) or
            files[56:88]!=placement[192:224] or files[88:120].hex()!=preparation_build):
        raise ValueError('Native file inventory belongs to another mount or initializer')
    inventory=b'LNN4FIL1'+struct.pack('<I',9);entries={}
    fixed={1:0x400000,2:0x400000,3:struct.unpack_from('<I',root,936)[0],
           4:0x400000,5:512,6:512,7:512,8:65536}
    for index,name in enumerate(NAMES):
        size=struct.unpack_from('<I',files,120+36*index)[0];digest=files[124+36*index:156+36*index]
        if (not 0<size<=0x400000 or index in fixed and size!=fixed[index] or
                digest in (bytes(32),b'\xff'*32)):
            raise ValueError('Invalid fixed native file inventory entry')
        inventory+=struct.pack('<2I',len(name),size)+name.encode('ascii')+digest
        entries[name]=dict(bytes=size,sha256=digest.hex())
    if (files[444:476]!=_sha(inventory) or
            files[476:508]!=_sha(b'LNN4FSL1'+files[16:120]+files[444:476]) or
            bytes.fromhex(entries['RECOVERY.LOS']['sha256'])!=root[972:1004]):
        raise ValueError('Native file inventory digest, seal or Recovery differs')
    expected={0:_sha(policy),1:_sha(descriptor),2:_sha(root),3:_sha(evidence),
        4:_sha(b'LNN4RPL1'+placement+struct.pack('<I',len(map_data))+map_data),
        5:root[464+32*ce:496+32*ce],6:_sha(data+metadata+struct.pack('<I',next_row)),
        10:files[444:476],11:_sha(b'LNN4BOT1'+struct.pack('<4I',physical,128,4,0)+physical_hashes),
        13:_sha(b'LNN4INI1'+files[88:120]+_sha(encode_parameters(binding))+
                _sha(descriptor)+_sha(root))}
    if any(hashes[index]!=digest for index,digest in expected.items()):
        raise ValueError('Native relocation plan differs from its complete observed bindings')
    return dict(format='linnet-n58-read-only-relocation-plan-v1',epoch=struct.unpack_from('<I',files,16)[0],
        initializer_build_id=preparation_build,ce=ce,source_virtual_block=vb,source_physical_block=old,
        logical_block=logical,closing_sequence=closing,spare_physical_block=spare,spare_slot=slot,
        old_context_row=old_row,next_context_row=next_row,retained_seed_row=seed,apple_prefix_rows=prefix,
        physical_bytes=physical,bindings=dict(zip(BINDINGS,(value.hex() for value in hashes))),
        files=entries,frame_sha256=_sha(frame).hex(),native_read_only=True,write_authority=False,
        erase_lease=False,intents_published=False,hardware_qualified=False)
