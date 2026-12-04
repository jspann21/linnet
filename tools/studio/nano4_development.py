"""Prepare an explicitly non-installable image for native NAND/FAT boot work.

The private envelope is rejected by the ordinary LNOS reader and installer.
It has one build-pinned candidate, no A/B state or healthy-slot publication.
This module only writes host artifacts under out/; no device access.
"""
import hashlib
import json
from pathlib import Path
import struct
import zlib

from tools.link.nano4_monitor import _output
from tools.link.nano4_native_os import _image


def package(build_report, output):
    report, payload, _ = _image(build_report)
    if report['kind'] != 'os':
        raise ValueError('Standalone development requires the real native OS')
    if len(payload)>0x00400000-128:
        raise ValueError('Development envelope exceeds the native staging window')
    root = _output(output)
    root.mkdir(exist_ok=False)
    header = bytearray(128)
    struct.pack_into('<8s6I', header, 0, b'LNN4DEV1', 1, 128, 1285, 1,
                     len(payload), zlib.crc32(payload))
    header[32:64] = bytes.fromhex(report['build_id'])
    header[64:96] = hashlib.sha256(payload).digest()
    struct.pack_into('<II', header, 96, 0x08000000, 0x08000000)
    struct.pack_into('<I', header, 124, zlib.crc32(header[:124]))
    data = bytes(header) + payload
    (root / 'N58DEV.BIN').write_bytes(data)
    result = dict(format='linnet-n58-development-image-v1', bringup_only=True,
                  installation_authorized=False, durable_boot_state=False,
                  target_id='nano4g-n58s', build_id=report['build_id'],
                  code_profile=report['profile'], bytes=len(data),
                  sha256=hashlib.sha256(data).hexdigest(), header=header.hex(),
                  source_build_report=str(Path(build_report).resolve()))
    (root / 'image.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    return result


def load(directory):
    root = Path(directory)
    path = root / 'image.json'
    if path.is_symlink() or not 1 <= path.stat().st_size <= 65536:
        raise ValueError('Invalid native development image manifest')
    report = json.loads(path.read_text(encoding='utf-8'))
    image = root / 'N58DEV.BIN'
    if (report.get('format') != 'linnet-n58-development-image-v1' or
            report.get('bringup_only') is not True or report.get('installation_authorized') is not False or
            report.get('durable_boot_state') is not False or report.get('target_id') != 'nano4g-n58s' or
            image.is_symlink() or not 132 <= image.stat().st_size <= 0x00400000):
        raise ValueError('Invalid native development image policy/bounds')
    data = image.read_bytes()
    source, payload, _ = _image(report['source_build_report'])
    header = data[:128]
    if (len(data) != report.get('bytes') or hashlib.sha256(data).hexdigest() != report.get('sha256') or
            header.hex() != report.get('header') or header[:8] != b'LNN4DEV1' or
            struct.unpack_from('<6I', header, 8) != (1, 128, 1285, 1, len(payload), zlib.crc32(payload)) or
            header[32:64] != bytes.fromhex(source['build_id']) or source['kind'] != 'os' or
            header[64:96] != hashlib.sha256(payload).digest() or
            struct.unpack_from('<II', header, 96) != (0x08000000, 0x08000000) or any(header[104:124]) or
            struct.unpack_from('<I', header, 124)[0] != zlib.crc32(header[:124]) or data[128:] != payload):
        raise ValueError('Native development image differs from its real build')
    return report, data


def stage_on_apple(directory, identity, output):
    """Publish only the private candidate through Windows/Apple's own FTL.

    Firmware maintenance remains a separate, freshly admitted transaction.
    Existing different files are preserved, including a partial staging file.
    """
    image, data = load(directory)
    return _stage_on_apple(image, data, identity, output)


def stage_prebuilt_on_apple(preparation, identity, output):
    """Publish a cache-validated private envelope without developer build paths."""
    from tools.studio.nano4_setup_cache import publication_inputs
    image, data = publication_inputs(preparation)
    return _stage_on_apple(image, data, identity, output)


def _stage_on_apple(image, data, identity, output):
    import os
    from tools.content.media_volume import refresh
    from tools.content.guard import guard_volume, guarded_path
    from tools.studio.installer import _save
    identity = refresh(identity)
    if identity['target_id'] != 'nano4g-n58s' or identity.get('usb_vid_pid') != '05AC:1263':
        raise ValueError('Select the live Apple-mode Nano media volume')
    receipt = _output(output)
    if receipt.exists():
        raise ValueError('Choose a new development publication receipt')
    root = Path(identity['root'])
    system, temporary, destination = root / '.LINNET', root / '.LINNET/N58DEV.NEW', root / '.LINNET/N58DEV.BIN'
    guard_volume(identity)
    for path in (system, temporary, destination):guarded_path(path, root)
    if system.exists() and not system.is_dir():
        raise ValueError('The existing .LINNET path is not a directory')
    record = dict(format='linnet-n58-development-publication-v1', phase='selected',
                  target_id='nano4g-n58s', bringup_only=True, installation_authorized=False,
                  native_nand_writes=False, transport='Windows filesystem through Apple firmware',
                  identity=identity, image=image, created_system_directory=not system.exists(),
                  destination='.LINNET/N58DEV.BIN', staged_file='.LINNET/N58DEV.NEW')
    _save(receipt, record, replace=False, durable=True)
    try:
        if not system.exists():system.mkdir()
        guard_volume(identity)
        if destination.exists():
            if destination.stat().st_size != len(data) or destination.read_bytes() != data:
                raise ValueError('Preserve the different existing development image')
        else:
            record['phase'] = 'writing-private-image';_save(receipt, record, durable=True)
            with temporary.open('xb') as writer:
                writer.write(data);writer.flush();os.fsync(writer.fileno())
            guard_volume(identity);guarded_path(temporary, root);guarded_path(destination, root)
            if temporary.read_bytes() != data:
                raise OSError('Complete private image staging readback differs')
            temporary.rename(destination)
            with destination.open('r+b') as saved:os.fsync(saved.fileno())
        guard_volume(identity);guarded_path(destination, root)
        if destination.read_bytes() != data:
            raise OSError('Complete published private image readback differs')
        record.update(phase='private-image-published-verified', bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        return record
    except Exception as error:
        record.update(phase='failed', error_type=type(error).__name__, error=str(error))
        raise
    finally:
        _save(receipt, record, durable=True)


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-report', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(package(args.build_report, args.output), indent=2))
