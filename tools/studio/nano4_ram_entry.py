"""Compiler-free binding of a prebuilt Nano RAM admission stub.

The native payload's extent/CRC are data; the retained SRAM return monitor and
all instructions stay fixed. This is RAM entry only, never flash admission.
"""
import hashlib
import struct
import zlib

MAGIC = b'LNN4RAM1'
FORMAT = 'linnet-n58-native-ram-entry-template-v1'
KEYS = frozenset({'format','target_id','development_only','persistent_writes',
    'bytes','sha256','parameter_offset','code_sha256','return_bytes','return_sha256'})


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def encode(payload):
    if not isinstance(payload,bytes) or not 64<=len(payload)<=0x400000:
        raise ValueError('Invalid native RAM payload bounds')
    wire=MAGIC+struct.pack('<5I',1,32,len(payload),zlib.crc32(payload),0)
    return wire+struct.pack('<I',zlib.crc32(wire))


def decode(wire):
    if (not isinstance(wire,bytes) or len(wire)!=32 or wire[:8]!=MAGIC or
            struct.unpack_from('<2I',wire,8)!=(1,32) or
            not 64<=struct.unpack_from('<I',wire,16)[0]<=0x400000 or
            struct.unpack_from('<I',wire,24)[0] or
            struct.unpack_from('<I',wire,28)[0]!=zlib.crc32(wire[:28])):
        raise ValueError('Invalid native RAM admission parameters')
    return struct.unpack_from('<2I',wire,16)


def _offset(entry):
    if not isinstance(entry,bytes) or not 64<=len(entry)<=0x5000:
        raise ValueError('Invalid native RAM admission stub extent')
    offsets=[];start=0
    while True:
        at=entry.find(MAGIC,start)
        if at<0:break
        start=at+1
        if at&3:continue
        try:decode(entry[at:at+32])
        except ValueError:continue
        offsets.append(at)
    if len(offsets)!=1:
        raise ValueError('Expected one complete native RAM admission data record')
    return offsets[0]


def template(entry,return_code):
    if not isinstance(return_code,bytes) or not 32<=len(return_code)<=0xffb0:
        raise ValueError('Invalid retained SRAM monitor extent')
    at=_offset(entry)
    return dict(format=FORMAT,target_id='nano4g-n58s',development_only=True,persistent_writes=False,
        bytes=len(entry),sha256=_sha(entry),parameter_offset=at,
        code_sha256=_sha(entry[:at]+bytes(32)+entry[at+32:]),
        return_bytes=len(return_code),return_sha256=_sha(return_code))


def validate(report,entry,return_code):
    if (not isinstance(report,dict) or set(report)!=KEYS or
            report.get('format')!=FORMAT or report.get('target_id')!='nano4g-n58s' or
            report.get('development_only') is not True or report.get('persistent_writes') is not False or
            type(report.get('bytes')) is not int or type(report.get('return_bytes')) is not int or
            type(report.get('parameter_offset')) is not int or report!=template(entry,return_code)):
        raise ValueError('Native RAM admission template or return monitor differs')
    return report['parameter_offset']


def bind(report,entry,return_code,payload):
    at=validate(report,entry,return_code)
    result=entry[:at]+encode(payload)+entry[at+32:]
    if _sha(result[:at]+bytes(32)+result[at+32:])!=report['code_sha256']:
        raise ValueError('Native RAM binding changed executable bytes')
    return result
