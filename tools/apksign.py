"""Minimal APK writer + v1/v2 signer (pure Python + openssl CLI).

Adapted from the signer of the FalloutDroid project. Builds a ZIP from a
directory, keeps resources.arsc / media uncompressed and 4-byte aligned,
stores native libraries uncompressed and 16 KiB aligned, then signs with
JAR (v1, SHA-256) and APK Signature Scheme v2.
"""
import base64
import hashlib
import os
import struct
import subprocess
import tempfile
import zlib

STORE_EXTS = {'.arsc', '.mp4', '.mp3', '.ogg', '.wav', '.jpg', '.jpeg', '.png', '.webp'}


def _is_sig_file(rel):
    if not rel.startswith('META-INF/'):
        return False
    u = rel.upper()
    return u.endswith(('.SF', '.RSA', '.DSA', '.EC', 'MANIFEST.MF'))


def _alignment(rel):
    if rel.startswith('lib/') and rel.endswith('.so'):
        return 16384
    if rel == 'resources.arsc' or os.path.splitext(rel.lower())[1] in STORE_EXTS:
        return 4
    return 0          # 0 = deflate


def _wrap70(text):
    out = []
    for line in text.splitlines():
        b = line.encode('utf-8')
        out.append(b[:70].decode('utf-8'))
        b = b[70:]
        while b:
            out.append(' ' + b[:69].decode('utf-8'))
            b = b[69:]
    return '\r\n'.join(out) + '\r\n'


def _lp(data):
    return struct.pack('<I', len(data)) + data


def _merkle_root(sections):
    digests = []
    for sec in sections:
        for i in range(0, len(sec), 1 << 20):
            c = sec[i:i + (1 << 20)]
            digests.append(hashlib.sha256(b'\xa5' + struct.pack('<I', len(c)) + c).digest())
    return hashlib.sha256(b'\x5a' + struct.pack('<I', len(digests)) + b''.join(digests)).digest()


def _openssl(*args, data=None):
    return subprocess.run(['openssl', *args], input=data, check=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout


def build_and_sign(src_dir, out_apk, key_pem, cert_pem):
    cert_der = _openssl('x509', '-in', cert_pem, '-outform', 'DER')

    files = []
    for root, _, names in os.walk(src_dir):
        for n in names:
            full = os.path.join(root, n)
            rel = os.path.relpath(full, src_dir).replace(os.sep, '/')
            if not _is_sig_file(rel):
                files.append((rel, full))
    # AndroidManifest.xml first (some tools expect it), then sorted
    files.sort(key=lambda x: (x[0] != 'AndroidManifest.xml', x[0]))

    # ---- v1 ---------------------------------------------------------------
    mf = ['Manifest-Version: 1.0\r\nCreated-By: GTA3MP builder\r\n\r\n']
    for rel, full in files:
        with open(full, 'rb') as f:
            d = base64.b64encode(hashlib.sha256(f.read()).digest()).decode()
        mf.append((rel, _wrap70(f'Name: {rel}\r\nSHA-256-Digest: {d}') + '\r\n'))
    mf_bytes = (mf[0] + ''.join(sec for _, sec in mf[1:])).encode()
    sf = ['Signature-Version: 1.0\r\nCreated-By: GTA3MP builder\r\nSHA-256-Digest-Manifest: '
          + base64.b64encode(hashlib.sha256(mf_bytes).digest()).decode()
          + '\r\nX-Android-APK-Signed: 2\r\n\r\n']
    for rel, sec in mf[1:]:
        d = base64.b64encode(hashlib.sha256(sec.encode()).digest()).decode()
        sf.append(_wrap70(f'Name: {rel}\r\nSHA-256-Digest: {d}') + '\r\n')
    sf_bytes = ''.join(sf).encode()
    with tempfile.TemporaryDirectory() as td:
        p = os.path.join(td, 'sf')
        with open(p, 'wb') as f:
            f.write(sf_bytes)
        rsa_bytes = _openssl('cms', '-sign', '-binary', '-noattr', '-md', 'sha256', '-in', p,
                             '-signer', cert_pem, '-inkey', key_pem, '-outform', 'DER')

    entries = [('META-INF/MANIFEST.MF', mf_bytes), ('META-INF/CERT.SF', sf_bytes),
               ('META-INF/CERT.RSA', rsa_bytes)] + files

    # ---- zip -----------------------------------------------------------------
    body = bytearray()
    cd = []
    for name, src in entries:
        nb = name.encode()
        if isinstance(src, (bytes, bytearray)):
            raw = bytes(src)
        else:
            with open(src, 'rb') as f:
                raw = f.read()
        align = _alignment(name)
        crc = zlib.crc32(raw) & 0xffffffff
        if align:
            method, comp = 0, raw
        else:
            co = zlib.compressobj(9, zlib.DEFLATED, -15)
            method, comp = 8, co.compress(raw) + co.flush()
        off = len(body)
        extra = b''
        if align:
            base = off + 30 + len(nb)
            if base % align:
                # alignment extra field 0xd935 (as written by zipalign):
                # u16 id, u16 size, u16 alignment, zero padding
                n = (align - base % align) % align
                if n < 6:
                    n += align
                extra = struct.pack('<HHH', 0xd935, n - 4, align) + b'\x00' * (n - 6)
        body += struct.pack('<4sHHHHHIIIHH', b'PK\x03\x04', 20, 0x0800, method, 0, 0x2100,
                            crc, len(comp), len(raw), len(nb), len(extra)) + nb + extra + comp
        cd.append(struct.pack('<4sHHHHHHIIIHHHHHII', b'PK\x01\x02', 20, 20, 0x0800, method, 0,
                              0x2100, crc, len(comp), len(raw), len(nb), 0, 0, 0, 0, 0, off) + nb)
    cd_bytes = b''.join(cd)
    eocd = bytearray(struct.pack('<4sHHHHIIH', b'PK\x05\x06', 0, 0, len(cd), len(cd),
                                 len(cd_bytes), len(body), 0))
    before = bytes(body)

    # ---- v2 ---------------------------------------------------------------
    digest = _merkle_root([before, cd_bytes, bytes(eocd)])
    alg = 0x0103                      # RSASSA-PKCS1-v1_5 with SHA2-256
    signed_data = _lp(_lp(struct.pack('<I', alg) + _lp(digest))) + _lp(_lp(cert_der)) + _lp(b'')
    sig = _openssl('dgst', '-sha256', '-sign', key_pem, data=signed_data)
    pub = _openssl('pkey', '-in', key_pem, '-pubout', '-outform', 'DER')
    signer = _lp(_lp(signed_data) + _lp(_lp(struct.pack('<I', alg) + _lp(sig))) + _lp(pub))
    pair = struct.pack('<I', 0x7109871a) + _lp(signer)
    kv = struct.pack('<Q', len(pair)) + pair
    size_field = len(kv) + 8 + 16
    block = struct.pack('<Q', size_field) + kv + struct.pack('<Q', size_field) + b'APK Sig Block 42'
    struct.pack_into('<I', eocd, 16, len(before) + len(block))
    with open(out_apk, 'wb') as f:
        f.write(before)
        f.write(block)
        f.write(cd_bytes)
        f.write(eocd)
