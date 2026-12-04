"""Prepare a read-only Nano SRAM image candidate; no device access or install.

The fixed format-4 header authentication value is published model-wide data
in review 8037. The certificate comes from the pinned freemyipod container.
Only Linnet's original monitor and startup are packaged as executable code.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from tools.link.nano4_dfu import CONTAINER_SHA256, _read
from tools.link.nano4_monitor import _artifacts, _boot_artifacts, _output
from tools.studio.build import run, toolchain
from tools.studio.targets import ROOT

_BODY_BYTES = 0x1c000
_CERTIFICATE_BYTES = 702
# Valid only for the exact first 64 bytes constructed below, not arbitrary images.
_HEADER_AUTH = bytes.fromhex('9711b59214344bf231cf20fb2bfaf6a9')


def build(directory, container, output):
    monitor, code = _artifacts(directory)
    runtime, _ = _boot_artifacts(directory)
    if monitor.get('installation',{}).get('bound'):
        raise ValueError('Build an unbound prebuilt image, then bind its bytes without recompilation')
    destination = _output(output)
    destination.mkdir(exist_ok=False)
    original = _read(container, 131072, CONTAINER_SHA256)
    cert = bytearray(original[0x1fd40:0x1fd40 + _CERTIFICATE_BYTES])
    if cert[-4:] != b'RDDA':
        raise ValueError('Unexpected published certificate entry field')
    struct.pack_into('<I', cert, len(cert) - 4, 0x22000600)
    source = ROOT / 'targets/nano4g-n58s/bootstrap/image_entry.S'
    (destination / 'monitor.bin').write_bytes(code)
    chain = toolchain()
    obj = destination / 'entry.o'
    run([chain['compiler']['path'], '--target=arm-none-eabi', '-mcpu=arm1176jzf-s',
         '-marm', '-c', '-Wa,-I' + str(destination),
         '-DLINNET_PAYLOAD_BYTES=' + str(len(code)), source, '-o', obj])
    run([chain['objcopy']['path'], '-O', 'binary', '-j', '.text', obj,
         destination / 'entry.bin'])
    entry = (destination / 'entry.bin').read_bytes()
    # DFU retains the 0x600-byte outer header; NAND loads just the body.
    # A model-wide PC of 0x22000600 reaches the sled in DFU and entry in NAND.
    body = bytes.fromhex('0000a0e1') * (0x600 // 4) + entry
    if len(body) + 0x3000 > _BODY_BYTES:
        raise ValueError('Read-only candidate leaves insufficient BootROM stack space')
    cert_offset = _BODY_BYTES + 128
    data_bytes = cert_offset + len(cert)
    header = bytearray(0x600)
    header[:8] = b'87202.0\x04'
    struct.pack_into('<5I', header, 8, 0x600, _BODY_BYTES, data_bytes, cert_offset, len(cert))
    header[0x40:0x50] = _HEADER_AUTH
    image = bytes(header) + body.ljust(_BODY_BYTES, b'\0') + bytes(128) + bytes(cert)
    path = destination / 'monitor.img1'
    path.write_bytes(image)
    packed = bytes(header) + body + bytes(cert)
    if len(packed) > 0xffb0:
        raise ValueError('Packed first stage exceeds the verified maintenance staging window; use this loader in RAM only')
    (destination / 'monitor.packed').write_bytes(packed)
    report = dict(format='linnet-n58-readonly-image-candidate-v1', target_id='nano4g-n58s',
                  monitor_build_id=monitor['build_id'], bytes=len(image),
                  boot_monitor_build_id=runtime['build_id'],
                  boot_entry_address=runtime['entry_address'],
                  sha256=hashlib.sha256(image).hexdigest(),
                  header_sha256=hashlib.sha256(header[:64]).hexdigest(),
                  source_sha256=hashlib.sha256(source.read_bytes()).hexdigest(),
                  entry_bytes=len(entry) - len(code),
                  packed_bytes=len(packed), packed_sha256=hashlib.sha256(packed).hexdigest(),
                  prefix_bytes=0x600 + len(body), certificate_offset=0x600 + cert_offset,
                  certificate_bytes=len(cert),
                  boot_block_logical_sha256=hashlib.sha256(image.ljust(128 * 1536, b'\0')).hexdigest(),
                  compiler_sha256=chain['compiler']['sha256'],
                  dfu_entry=0x22000600, nand_body_entry=0x22000600,
                  monitor_entry=0x22000050, persistent_write_commands=False,
                  hardware_verified=False, standalone_boot_verified=False,
                  installation_authorized=False)
    if runtime.get('development_only') and not runtime.get('guarded_recovery_runtime'):
        report.update(development_only=True, durable_boot_state=False,
                      native_os_build_id=runtime['development_image']['build_id'])
    if runtime.get('guarded_recovery_runtime') is True:
        report.update(development_only=True,durable_boot_state=False,recovery_only=True,
            guarded_recovery_source=True,installation_authorized=False)
    if monitor.get('installation') is not None:
        binding=monitor['installation']
        if binding['bound']:
            raise ValueError('Build the unbound prebuilt image first; bind its bytes without recompilation')
        start=image.find(code)
        if start<0 or start!=image.rfind(code) or packed.find(code)!=start or packed.rfind(code)!=start:
            raise ValueError('Prebuilt binding loader is not uniquely located in both image forms')
        offset=start+binding['offset_in_monitor']
        descriptor=code[binding['offset_in_monitor']:binding['offset_in_monitor']+256]
        report['installation_template']=dict(format=binding['format'],bytes=256,
            offset_in_image=offset,offset_in_packed=offset,descriptor=descriptor.hex())
    (destination / 'image.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--container', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(build(args.directory, args.container, args.output), indent=2))
