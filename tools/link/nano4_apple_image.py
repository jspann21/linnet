"""Read-only authentication of original Nano 4G Apple boot images on Windows.

Use the Windows certificate decoder and RSA implementation. The trust anchor
is the S5L8720 public signing chain in Apple's published firmware, shared across
firmware versions and physical iPods. This module has no USB or flash operations
and never authorizes installation merely because a signature verifies.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import hashlib
import json
import os
from pathlib import Path
import struct
import tomllib

from tools.studio.targets import ROOT


def _policy():
    return tomllib.loads((ROOT / 'targets/nano4g-n58s/boot-route.toml').read_text(encoding='utf-8'))


class _Blob(c.Structure):
    _fields_ = [('size', w.DWORD), ('data', c.c_void_p)]


class _Algorithm(c.Structure):
    _fields_ = [('oid', c.c_char_p), ('parameters', _Blob)]


class _Bits(c.Structure):
    _fields_ = [('size', w.DWORD), ('data', c.c_void_p), ('unused_bits', w.DWORD)]


class _PublicKey(c.Structure):
    _fields_ = [('algorithm', _Algorithm), ('bits', _Bits)]


class _CertInfo(c.Structure):
    # Prefix through SubjectPublicKeyInfo of Windows CERT_INFO. Crypt32 owns it.
    _fields_ = [('version', w.DWORD), ('serial', _Blob), ('signature', _Algorithm),
                ('issuer', _Blob), ('not_before', w.FILETIME), ('not_after', w.FILETIME),
                ('subject', _Blob), ('public_key', _PublicKey)]


class _CertContext(c.Structure):
    _fields_ = [('encoding', w.DWORD), ('encoded', c.c_void_p), ('size', w.DWORD),
                ('info', c.POINTER(_CertInfo)), ('store', c.c_void_p)]


class _Padding(c.Structure):
    _fields_ = [('algorithm', c.c_wchar_p)]


def _verify_signature(certificate, digest, signature):
    if os.name != 'nt':
        raise RuntimeError('Nano Apple image authentication currently requires Windows')
    crypto = c.WinDLL('crypt32', use_last_error=True)
    bcrypt = c.WinDLL('bcrypt')
    crypto.CertCreateCertificateContext.argtypes = [w.DWORD, c.c_void_p, w.DWORD]
    crypto.CertCreateCertificateContext.restype = c.POINTER(_CertContext)
    crypto.CertFreeCertificateContext.argtypes = [c.POINTER(_CertContext)]
    crypto.CertFreeCertificateContext.restype = w.BOOL
    crypto.CryptImportPublicKeyInfoEx2.argtypes = [w.DWORD, c.POINTER(_PublicKey), w.DWORD,
                                                  c.c_void_p, c.POINTER(c.c_void_p)]
    crypto.CryptImportPublicKeyInfoEx2.restype = w.BOOL
    bcrypt.BCryptVerifySignature.argtypes = [c.c_void_p, c.POINTER(_Padding), c.c_void_p,
                                            w.ULONG, c.c_void_p, w.ULONG, w.ULONG]
    bcrypt.BCryptVerifySignature.restype = c.c_long
    bcrypt.BCryptDestroyKey.argtypes = [c.c_void_p]
    bcrypt.BCryptDestroyKey.restype = c.c_long
    encoded = c.create_string_buffer(certificate)
    context = crypto.CertCreateCertificateContext(1, encoded, len(certificate))
    if not context:
        raise c.WinError(c.get_last_error())
    key = c.c_void_p()
    try:
        if not crypto.CryptImportPublicKeyInfoEx2(1, c.byref(context.contents.info.contents.public_key),
                                                 0, None, c.byref(key)):
            raise c.WinError(c.get_last_error())
        padding = _Padding('SHA1')  # Original Apple IMG1 signature algorithm.
        hashed = c.create_string_buffer(digest, len(digest))
        signed = c.create_string_buffer(signature, len(signature))
        status = bcrypt.BCryptVerifySignature(key, c.byref(padding), hashed, len(digest),
                                              signed, len(signature), 2)
        if status:
            raise ValueError('Original Apple boot-image signature did not verify')
    finally:
        if key.value:
            bcrypt.BCryptDestroyKey(key)
        crypto.CertFreeCertificateContext(context)


def authenticate(image):
    policy = _policy()
    trust = policy['apple_image']
    if not isinstance(image, bytes) or not 0x600 + 16 <= len(image) <= 0x600 + trust['max_data_bytes']:
        raise ValueError('Original Nano Apple image has invalid size')
    if image[:8] != b'87202.0\x03':
        raise ValueError('Expected an original encrypted S5L8720 Apple IMG1')
    entry, body_bytes, data_bytes, cert_offset, cert_bytes = struct.unpack_from('<5I', image, 8)
    if not (16 <= body_bytes <= trust['max_data_bytes'] and body_bytes % 16 == 0 and
            entry < body_bytes and entry % 4 == 0 and
            cert_offset == body_bytes + trust['signature_bytes'] and
            cert_bytes == trust['certificate_chain_bytes'] and
            data_bytes == cert_offset + cert_bytes and len(image) == 0x600 + data_bytes):
        raise ValueError('Original Nano Apple image has inconsistent IMG1 bounds')
    signed_end = 0x600 + body_bytes
    cert_start = 0x600 + cert_offset
    chain = image[cert_start:]
    leaf = chain[:trust['leaf_certificate_bytes']]
    if (hashlib.sha256(chain).hexdigest() != trust['certificate_chain_sha256'] or
            hashlib.sha256(leaf).hexdigest() != trust['leaf_certificate_sha256']):
        raise ValueError('Unrecognized S5L8720 Apple certificate chain')
    _verify_signature(leaf, hashlib.sha1(image[:signed_end]).digest(), image[signed_end:cert_start])
    sha1 = hashlib.sha1(image).hexdigest()
    return dict(format='linnet-n58-apple-image-authentication-v1', target_id=policy['target_id'],
                bytes=len(image), sha256=hashlib.sha256(image).hexdigest(), sha1=sha1,
                certificate_chain_verified=True, apple_signature_verified=True,
                published_installer_hash_match=sha1 == trust['upstream_allowed_image_sha1'],
                installation_authorized=False, persistent_writes=False)


def inspect(path):
    source = Path(path)
    limit = 0x600 + _policy()['apple_image']['max_data_bytes']
    if source.is_symlink() or not source.is_file() or not 0x610 <= source.stat().st_size <= limit:
        raise ValueError('Expected a bounded original Apple boot-image file')
    with source.open('rb') as stream:
        image = stream.read(limit + 1)
    return authenticate(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--image', required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.image), indent=2))


if __name__ == '__main__':
    main()
