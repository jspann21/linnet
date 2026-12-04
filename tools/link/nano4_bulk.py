"""Fixed wire format for the installed Nano OS RAM upload. No device I/O."""
import hashlib,struct,zlib
DATA=65504

def _nonce(value):
 if not isinstance(value,bytes)or len(value)!=16 or value in(bytes(16),b'\xff'*16):raise ValueError('Invalid fresh upload nonce')
 return value

def context(identity,native,*,filesystem_generation=1):
 if type(filesystem_generation)is not int or filesystem_generation not in(0,1):raise ValueError('Invalid confirmed filesystem generation')
 if identity.get('target_id')!='nano4g-n58s'or identity.get('image_kind')!='os'or not identity.get('healthy')or native.get('state')!=1 or not native.get('startup_confirmed')or native.get('error')or native.get('attempt_pending'):raise ValueError('Select the exact confirmed native OS')
 slot=native.get('running_slot');slots=native.get('slots')
 if (native.get('root_masks')!=0x707 or native.get('candidate_slot')!=255 or
     type(slot)is not int or slot not in(0,1)or native.get('confirmed_slot')!=slot or
     not isinstance(slots,list)or len(slots)!=2 or not isinstance(slots[slot],dict)or
     not native.get('native_write_candidate_ready')or
     slots[slot].get('build_id')!=identity.get('build_id')or
     slots[slot].get('sha256')!=identity.get('image_sha256')):raise ValueError('Native slot and running image differ')
 values=[]
 for value in(identity.get('build_id'),native.get('installation_id'),native.get('root_sha256'),identity.get('image_sha256')):
  if not isinstance(value,str)or len(value)!=64 or any(c not in'0123456789abcdef'for c in value)or value in('0'*64,'f'*64):raise ValueError('Invalid upload identity digest')
  values.append(bytes.fromhex(value))
 root=native.get('root_generation');epoch=native.get('source_epoch');boot=native.get('boot_generation');running=native.get('running_generation')
 if type(root)is not int or not 0<root<2**64 or any(type(v)is not int or not 0<v<2**32 for v in(epoch,boot,running))or running!=identity.get('generation'):raise ValueError('Invalid upload lifetime')
 # A previously confirmed boot uses adapter0; publishing health rebinds adapter1.
 # Both remain bound to the complete live image/Root/epoch context.
 return b''.join(values)+struct.pack('<Q6I',root,epoch,boot,running,filesystem_generation,1,0)

def begin(data,current,nonce,prior=bytes(16)):
 if not isinstance(data,bytes)or not 192<=len(data)<=0x400000 or not isinstance(current,bytes)or len(current)!=160 or not isinstance(prior,bytes)or len(prior)!=16:raise ValueError('Invalid RAM upload bounds')
 _nonce(nonce)
 if nonce==prior:raise ValueError('Upload nonce must change')
 w=bytearray(256);w[:8]=b'LNN4BST1';struct.pack_into('<II',w,8,1,len(data));w[16:176]=current;w[176:208]=hashlib.sha256(data).digest();struct.pack_into('<I',w,208,zlib.crc32(data));w[212:228]=nonce;w[228:244]=prior;struct.pack_into('<I',w,252,zlib.crc32(w[:252]));return bytes(w)

def packet(data,offset,nonce):
 _nonce(nonce)
 if not isinstance(data,bytes)or not 192<=len(data)<=0x400000 or type(offset)is not int or not 0<=offset<len(data)or offset%DATA:raise ValueError('Invalid contiguous upload offset')
 take=min(DATA,len(data)-offset);w=bytearray(65536);w[:8]=b'LNN4BSC1';w[8:24]=nonce;struct.pack_into('<II',w,24,offset,take);w[32:32+take]=data[offset:offset+take];return bytes(w)

def cdb(command,packet_crc=0):
 if command not in(0xc8,0xc9,0xca)or type(packet_crc)is not int or not 0<=packet_crc<2**32 or command!=0xc9 and packet_crc:raise ValueError('Invalid bulk upload command')
 return bytes((command,1))+b'LNN4'+struct.pack('>IIH',65536 if command==0xc9 else 256,packet_crc,0)

def status(raw,current):
 if not isinstance(raw,bytes)or len(raw)!=256 or raw[:8]!=b'LNN4BSS1'or zlib.crc32(raw[:252])!=struct.unpack_from('<I',raw,252)[0]:raise ValueError('Invalid fixed upload status CRC')
 version,n,phase,error,size,received=struct.unpack_from('<6I',raw,8);expected_crc,crc,flags=struct.unpack_from('<3I',raw,240)
 if (version,n)!=(1,256)or phase>4 or flags&~31 or not flags&1 or raw[32:192]!=current:raise ValueError('Upload status version or context differs')
 if bool(flags&8)!=(phase==2)or bool(flags&16)!=(phase==3):raise ValueError('Contradictory upload status flags')
 if phase==0:
  if any(raw[20:32])or any(raw[192:240])or expected_crc or crc!=0xffffffff or flags&~3:raise ValueError('Invalid idle upload status')
 else:
  _nonce(raw[192:208])
  if not 192<=size<=0x400000 or received>size or raw[208:240]in(bytes(32),b'\xff'*32)or phase in(1,2)and error or phase==4 and not 1<=error<=6 or phase==3 and error not in(0,7):raise ValueError('Invalid upload status progress')
  if phase==1 and(received>=size or received%DATA)or phase in(2,3)and(received!=size or crc!=expected_crc):raise ValueError('Invalid upload status completion')
 return dict(phase=phase,error=error,size=size,received=received,nonce=raw[192:208].hex(),sha256=raw[208:240].hex(),expected_crc32=expected_crc,crc32=crc,ready=bool(flags&2),current=bool(flags&4),flags=flags)

def probe(session,identity,native):
 """Require the installed OS upload protocol and an idle, matching context."""
 from .protocol import Command
 raw=session.request(Command.NANO4_BULK_STATE)
 if not isinstance(raw,bytes)or len(raw)!=256:raise ValueError('Invalid bulk status size')
 current=context(identity,native,filesystem_generation=struct.unpack_from('<I',raw,180)[0])
 observed=status(raw,current)
 if observed['phase']!=0 or not observed['ready']:raise ValueError('Inspect the existing Nano RAM upload before starting another')
 return current,observed
