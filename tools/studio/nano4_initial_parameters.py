"""Data-only initial native preparation binding; no compiler or device I/O.

Package identity and all subsequent native physical/readback admission remain
independent. This codec supplies no installation or persistent-write authority.
"""
import hashlib
import struct
import zlib

from tools.link.nano4_recovery_installation import inspect as installation_info

MAGIC = b'LNN4IPP1'
SIZE = 512
KEYS = frozenset({'current_bytes','current_sha256','desired_bytes','desired_sha256',
                  'apple_bytes','installation','initial_os'})


def _digest(value):
    if (not isinstance(value,str) or len(value)!=64 or value.lower()!=value or
            any(c not in '0123456789abcdef' for c in value) or value in ('0'*64,'f'*64)):
        raise ValueError('Invalid initial preparation digest')
    return bytes.fromhex(value)


def decode(data, *, require_bound=True):
    if (type(require_bound) is not bool or not isinstance(data,bytes) or len(data)!=SIZE or
            data[:8]!=MAGIC or struct.unpack_from('<2I',data,8)!=(1,SIZE) or
            struct.unpack_from('<I',data,36)[0] or data[392:508]!=bytes(116) or
            zlib.crc32(data[:508])!=struct.unpack_from('<I',data,508)[0]):
        raise ValueError('Invalid initial preparation parameter record')
    flags,current,desired,apple,os_bytes=struct.unpack_from('<5I',data,16)
    if flags not in (0,1) or any(not 1552<=n<=0x25200 for n in (current,desired,apple)):
        raise ValueError('Invalid initial preparation image bounds')
    descriptor=data[104:360];info=installation_info(descriptor,require_bound=require_bound)
    if not info['development']:
        raise ValueError('Initial preparation remains a private candidate')
    initial=None
    if flags:
        if not 192<=os_bytes<=0x400000:
            raise ValueError('Invalid initial native OS extent')
        initial=dict(bytes=os_bytes,sha256=_digest(data[360:392].hex()).hex())
    elif os_bytes or data[360:392]!=bytes(32):
        raise ValueError('Unexpected initial OS identity')
    return dict(current_bytes=current,current_sha256=_digest(data[40:72].hex()).hex(),
        desired_bytes=desired,desired_sha256=_digest(data[72:104].hex()).hex(),
        apple_bytes=apple,installation=descriptor.hex(),initial_os=initial)


def encode(binding, *, require_bound=True):
    if not isinstance(binding,dict) or set(binding)!=KEYS:
        raise ValueError('Expected the complete initial preparation binding')
    for name in ('current_bytes','desired_bytes','apple_bytes'):
        if type(binding[name]) is not int or not 1552<=binding[name]<=0x25200:
            raise ValueError('Invalid initial preparation image extent')
    initial=binding['initial_os']
    if initial is not None and (not isinstance(initial,dict) or set(initial)!={'bytes','sha256'} or
            type(initial['bytes']) is not int or not 192<=initial['bytes']<=0x400000):
        raise ValueError('Invalid initial OS binding')
    descriptor=binding['installation']
    if (not isinstance(descriptor,str) or len(descriptor)!=512 or descriptor.lower()!=descriptor or
            any(c not in '0123456789abcdef' for c in descriptor)):
        raise ValueError('Invalid initial INS2 binding')
    data=bytearray(SIZE);data[:8]=MAGIC
    struct.pack_into('<8I',data,8,1,SIZE,int(initial is not None),binding['current_bytes'],
        binding['desired_bytes'],binding['apple_bytes'],initial['bytes'] if initial else 0,0)
    data[40:72]=_digest(binding['current_sha256']);data[72:104]=_digest(binding['desired_sha256'])
    data[104:360]=bytes.fromhex(descriptor)
    if initial:data[360:392]=_digest(initial['sha256'])
    struct.pack_into('<I',data,508,zlib.crc32(data[:508]))
    result=bytes(data)
    if decode(result,require_bound=require_bound)!=binding:
        raise ValueError('Initial parameter canonicalization differs')
    return result


def _sha(data):
    return hashlib.sha256(data).hexdigest()


TEMPLATE = 'linnet-n58-initial-preparation-template-v1'
BOUND = 'linnet-n58-bound-initial-preparation-v1'
TEMPLATE_KEYS = frozenset({'format','target_id','development_only','installation_authorized',
    'write_authority','build_id','bytes','sha256','parameter_offset','parameters_sha256','code_sha256'})


def _image(data):
    from tools.inspect.image import inspect
    if not isinstance(data,bytes) or not 192<=len(data)<=0x400000:
        raise ValueError('Invalid native preparation image extent')
    info=inspect(data)
    if (info['target_id']!='nano4g-n58s' or info['profile']!='release' or
            info['load_address']!=0x08000000 or info['entry_address']!=0x08000000):
        raise ValueError('Expected the private native Nano preparation role')
    return info


def _code(data,offset):
    return _sha(data[128:offset]+bytes(SIZE)+data[offset+SIZE:])


def preparation_template(image):
    """Describe a built candidate's one data record; supplies no authenticity."""
    info=_image(image);candidates=[];start=128
    while True:
        at=image.find(MAGIC,start)
        if at<0:break
        start=at+1
        if at&3 or at>len(image)-SIZE:continue
        try:decode(image[at:at+SIZE])
        except ValueError:continue
        candidates.append(at)
    if len(candidates)!=1:
        raise ValueError('Preparation image must contain one complete canonical parameter record')
    offset=candidates[0]
    return dict(format=TEMPLATE,target_id='nano4g-n58s',development_only=True,
        installation_authorized=False,write_authority=False,build_id=info['build_id'],
        bytes=len(image),sha256=info['sha256'],parameter_offset=offset,
        parameters_sha256=_sha(image[offset:offset+SIZE]),code_sha256=_code(image,offset))


def validate_template(report,image):
    if (not isinstance(report,dict) or set(report)!=TEMPLATE_KEYS or
            report.get('format')!=TEMPLATE or report.get('target_id')!='nano4g-n58s' or
            report.get('development_only') is not True or report.get('installation_authorized') is not False or
            report.get('write_authority') is not False or type(report.get('bytes')) is not int or
            type(report.get('parameter_offset')) is not int):
        raise ValueError('Invalid private preparation template policy')
    expected=preparation_template(image)
    if report!=expected:
        raise ValueError('Preparation template differs from its pinned image')
    return decode(image[report['parameter_offset']:report['parameter_offset']+SIZE])


def bind_preparation(report,image,binding):
    """Rebind data in a selected prebuilt image without compiling any code.

    The caller derives current/desired boot hashes from its separately validated
    artifacts. INS2 may change only its random installation ID and CRC; immutable
    R, Apple identity, OS image and desired image extent remain package-bound.
    Native preparation still checks the actual files, prefixes and storage.
    """
    from tools.inspect.image import pack
    original=validate_template(report,image);wire=encode(binding)
    old=bytes.fromhex(original['installation']);new=bytes.fromhex(binding['installation'])
    if (old[:32]!=new[:32] or old[64:252]!=new[64:252] or
            any(original[name]!=binding[name] for name in ('apple_bytes','desired_bytes','initial_os'))):
        raise ValueError('Initial binding changes immutable package identities')
    offset=report['parameter_offset'];payload=image[128:offset]+wire+image[offset+SIZE:]
    bound=pack(payload,'release',report['build_id'],0x08000000,0x08000000,'nano4g-n58s')
    if _code(bound,offset)!=report['code_sha256']:
        raise ValueError('Initial binding changed executable template bytes')
    result=dict(format=BOUND,target_id='nano4g-n58s',development_only=True,
        installation_authorized=False,write_authority=False,template_sha256=report['sha256'],
        build_id=report['build_id'],bytes=len(bound),sha256=_sha(bound),
        parameters_sha256=_sha(wire),code_sha256=report['code_sha256'])
    return result,bound


def validate_bound(template,original,report,image):
    validate_template(template,original);_image(image)
    offset=template['parameter_offset']
    expected,data=bind_preparation(template,original,decode(image[offset:offset+SIZE]))
    if not isinstance(report,dict) or report!=expected or data!=image:
        raise ValueError('Bound preparation differs from its canonical template and data')
    return decode(image[offset:offset+SIZE])
