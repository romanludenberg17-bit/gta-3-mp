#!/usr/bin/env python3
"""Downloads the build tools into tools/cache (git-ignored):
smali/baksmali (+deps), d8 (r8), apksig, the public AOSP test key.
The Android NDK is looked up in $ANDROID_NDK_HOME, /opt/ndk/android-ndk-r27c
or downloaded with --ndk.
"""
import hashlib
import os
import subprocess
import sys
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(HERE, 'cache')
GOOGLE = 'https://dl.google.com/android/maven2/'
CENTRAL = 'https://repo1.maven.org/maven2/'

JARS = [
    (GOOGLE, 'com/android/tools/smali/smali/3.0.9/smali-3.0.9.jar'),
    (GOOGLE, 'com/android/tools/smali/smali-baksmali/3.0.9/smali-baksmali-3.0.9.jar'),
    (GOOGLE, 'com/android/tools/smali/smali-dexlib2/3.0.9/smali-dexlib2-3.0.9.jar'),
    (GOOGLE, 'com/android/tools/smali/smali-util/3.0.9/smali-util-3.0.9.jar'),
    (GOOGLE, 'com/android/tools/r8/8.5.35/r8-8.5.35.jar'),
    (GOOGLE, 'com/android/tools/build/apksig/8.5.2/apksig-8.5.2.jar'),
    (CENTRAL, 'com/google/guava/guava/31.1-android/guava-31.1-android.jar'),
    (CENTRAL, 'com/google/guava/failureaccess/1.0.1/failureaccess-1.0.1.jar'),
    (CENTRAL, 'com/beust/jcommander/1.64/jcommander-1.64.jar'),
    (CENTRAL, 'org/antlr/antlr-runtime/3.5.2/antlr-runtime-3.5.2.jar'),
    (CENTRAL, 'org/antlr/stringtemplate/3.2.1/stringtemplate-3.2.1.jar'),
    (CENTRAL, 'antlr/antlr/2.7.7/antlr-2.7.7.jar'),
]

TESTKEY_BASE = 'https://raw.githubusercontent.com/aosp-mirror/platform_build/master/target/product/security/'
# SHA-256 of the AOSP testkey certificate (the one the GTA III v1.9 "patched" APK uses)
TESTKEY_CERT_SHA256 = 'A40DA80A59D170CAA950CF15C18C454D47A39B26989D8B640ECD745BA71BF5DC'

NDK_URL = 'https://dl.google.com/android/repository/android-ndk-r27c-linux.zip'


def fetch(url, dst):
    if os.path.exists(dst) and os.path.getsize(dst) > 0:
        return
    print('  downloading', url)
    tmp = dst + '.part'
    with urllib.request.urlopen(url) as r, open(tmp, 'wb') as f:
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b)
    os.replace(tmp, dst)


def jar_classpath():
    return os.pathsep.join(os.path.join(CACHE, os.path.basename(p)) for _, p in JARS)


def find_ndk():
    for c in (os.environ.get('ANDROID_NDK_HOME'), os.environ.get('ANDROID_NDK_ROOT'),
              '/opt/ndk/android-ndk-r27c', os.path.join(CACHE, 'android-ndk-r27c')):
        if c and os.path.isdir(os.path.join(c, 'toolchains', 'llvm')):
            return c
    return None


def main(download_ndk=False):
    os.makedirs(CACHE, exist_ok=True)
    for base, path in JARS:
        fetch(base + path, os.path.join(CACHE, os.path.basename(path)))
    for f in ('testkey.pk8', 'testkey.x509.pem'):
        fetch(TESTKEY_BASE + f, os.path.join(CACHE, f))
    key_pem = os.path.join(CACHE, 'testkey.key.pem')
    if not os.path.exists(key_pem):
        subprocess.run(['openssl', 'pkcs8', '-inform', 'DER', '-nocrypt', '-in',
                        os.path.join(CACHE, 'testkey.pk8'), '-out', key_pem], check=True)
    der = subprocess.check_output(['openssl', 'x509', '-in', os.path.join(CACHE, 'testkey.x509.pem'),
                                   '-outform', 'DER'])
    if hashlib.sha256(der).hexdigest().upper() != TESTKEY_CERT_SHA256:
        sys.exit('testkey certificate fingerprint mismatch')
    if not find_ndk():
        if not download_ndk:
            sys.exit('Android NDK not found: set ANDROID_NDK_HOME or run tools/fetch_tools.py --ndk')
        z = os.path.join(CACHE, 'ndk.zip')
        fetch(NDK_URL, z)
        with zipfile.ZipFile(z) as zf:
            zf.extractall(CACHE)
        os.unlink(z)
        # zipfile drops the executable bits
        for root, _, names in os.walk(os.path.join(CACHE, 'android-ndk-r27c')):
            for n in names:
                p = os.path.join(root, n)
                os.chmod(p, os.stat(p).st_mode | 0o755)
    print('tools OK, NDK:', find_ndk())


if __name__ == '__main__':
    main('--ndk' in sys.argv)
