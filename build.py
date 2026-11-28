#!/usr/bin/env python3
"""GTA3MP: one-command build of the multiplayer client APK + server.

    python3 build.py path/to/GTA-III-v1.9.apk

Input: the user's own GTA III v1.9 APK (arm64-v8a libR1.so). Nothing from the
game is stored in this repository; the build patches the given APK:
  * classes.dex : GTA3.<clinit> also loads libgta3mp.so (after libR1.so),
                  GTA3.onCreate calls com.gta3mp.MP.onCreate(this)
  * classes2.dex: com.gta3mp.MP (connection dialog, chat button, JNI bridge)
  * lib/arm64-v8a/libgta3mp.so (client/native + shared/mpnet.c)
  * lib/armeabi-v7a removed (the multiplayer layer is arm64 only)
signs it with the public AOSP test key (the same key as the "patched" v1.9
APK, so it installs over it and keeps the game data) and builds the server.

Outputs (output/):
  GTA3MP-v<ver>.apk, gta3mp-server (Linux build of the dedicated server)
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import zipfile

VERSION_NAME = '0.5.8'

ROOT = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(ROOT, 'build')
OUT = os.path.join(ROOT, 'output')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import apksign      # noqa: E402
import fetch_tools  # noqa: E402

CACHE = fetch_tools.CACHE
# arm64 libR1.so of GTA III v1.9 that all offsets in client/native/game.h were taken from
KNOWN_LIBR1_SHA256 = '71ec310e0c0bbc47d5c2bf0153a476ffe3a18c1ce0eb69185e0a7e6a52ff3873'
# the same build with the Russian translation (only the language table and the
# font width tables in .data differ: code and symbols are identical)
KNOWN_LIBR1_RUS_SHA256 = '4c1b4c2b231366e60f5c0dbc14b07f4807ff628557f15dcb76784c680b9f5292'


def _default_server():
    p = os.path.join(ROOT, 'client/server.txt')
    if os.path.isfile(p):
        for line in open(p, encoding='utf-8'):
            line = line.strip()
            if line and not line.startswith('#'):
                return line
    return ''


DEFAULT_SERVER = _default_server()

RUS_FILES = ('assets/TEXT/french.gxt', 'assets/assetfile.txt', 'assets/models/fonts.txd',
             'lib/arm64-v8a/libR1.so')


def add_menu_art(tree):
    """The pause/main menu background: our picture (with its own logo) instead of the
    game's background; the character cut-outs and the old logos become transparent.
    The picture also goes to assets/gta3mp/ for the PC-style pause menu overlay."""
    src = os.path.join(ROOT, 'client/branding/menu_bg.jpg')
    os.makedirs(os.path.join(tree, 'assets/gta3mp'), exist_ok=True)
    shutil.copy(src, os.path.join(tree, 'assets/gta3mp/menu_bg.jpg'))
    try:
        from PIL import Image
    except ImportError:
        print('   (Pillow not installed: game menu textures unchanged)')
        return
    menu = os.path.join(tree, 'assets/es2/menu')
    if not os.path.isdir(menu):
        return
    bg = os.path.join(menu, 'mm_bg_43.png')
    if os.path.isfile(bg):
        size = Image.open(bg).size
        Image.open(src).convert('RGB').resize(size, Image.LANCZOS).save(bg)
    for f in os.listdir(menu):
        if f.startswith(('mm_char_', 'mm_logo')) and f.endswith('.png'):
            p = os.path.join(menu, f)
            Image.new('RGBA', Image.open(p).size, (0, 0, 0, 0)).save(p)


def run(*cmd, **kw):
    kw.setdefault('check', True)
    return subprocess.run(list(cmd), **kw)


def java(main, *args, cp=None):
    run('java', '-cp', cp or fetch_tools.jar_classpath(), main, *args,
        stderr=subprocess.PIPE)


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def patch_smali(path):
    s = open(path, encoding='utf-8').read()
    load_r1 = ('    const-string v0, "R1"\n\n'
               '    invoke-static {v0}, Ljava/lang/System;->loadLibrary(Ljava/lang/String;)V\n')
    if s.count(load_r1) != 1:
        sys.exit('GTA3.smali: loadLibrary("R1") pattern not found - unsupported APK')
    # MP.loadNative() installs the crash handler and loads libgta3mp.so without throwing
    s = s.replace(load_r1, load_r1 +
                  '\n    invoke-static {}, Lcom/gta3mp/MP;->loadNative()V\n')

    m = re.search(r'\.method public onCreate\(Landroid/os/Bundle;\)V\n(.*?)\.end method', s, re.S)
    if not m:
        sys.exit('GTA3.smali: onCreate not found')
    body = m.group(1)
    sup = ('    invoke-super {p0, p1}, Lcom/wardrumstudios/utils/WarMedia;->onCreate(Landroid/os/Bundle;)V\n\n'
           '    return-void\n')
    if body.count(sup) != 1:
        sys.exit('GTA3.smali: onCreate tail pattern not found')
    body2 = body.replace(sup, sup.replace(
        '    return-void\n',
        '    invoke-static {p0}, Lcom/gta3mp/MP;->onCreate(Landroid/app/Activity;)V\n\n    return-void\n'))
    s = s[:m.start(1)] + body2 + s[m.end(1):]
    open(path, 'w', encoding='utf-8').write(s)


# Diagnostic variants (python3 build.py <apk> --variant NAME): each adds one change, so a
# crash can be bisected on the device.
VARIANTS = {
    'resign':  'original APK, only re-packed and re-signed by tools/apksign.py',
    'no32':    'resign + lib/armeabi-v7a removed',
    'nohooks': 'full GTA3MP (Java + libgta3mp.so) but no game hooks installed',
    'full':    'full GTA3MP (default)',
}


def build_native(ndk, extra=()):
    cc = os.path.join(ndk, 'toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang')
    out = os.path.join(BUILD, 'libgta3mp.so')
    run(cc, '-O2', '-Wall', '-Wextra', '-Werror', '-std=gnu11', '-fPIC', '-shared',
        '-fvisibility=hidden', '-fstack-protector-strong',
        f'-DGTA3MP_VERSION="{VERSION_NAME}"', *extra,
        '-Wl,-z,max-page-size=16384', '-Wl,--gc-sections', '-Wl,-z,relro,-z,now',
        '-o', out,
        os.path.join(ROOT, 'client/native/main.c'), os.path.join(ROOT, 'client/native/crash.c'),
        os.path.join(ROOT, 'client/native/rpc_client.c'),
        os.path.join(ROOT, 'shared/mpnet.c'),
        '-llog', '-ldl', '-lm')
    run(os.path.join(ndk, 'toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip'), '--strip-unneeded', out)
    return out


def build_java():
    jb = os.path.join(BUILD, 'java')
    shutil.rmtree(jb, ignore_errors=True)
    stubs, classes, dex = (os.path.join(jb, d) for d in ('stubs', 'classes', 'dex'))
    for d in (stubs, classes, dex):
        os.makedirs(d)
    src_stubs = [os.path.join(r, f) for r, _, fs in os.walk(os.path.join(ROOT, 'client/stubs'))
                 for f in fs if f.endswith('.java')]
    run('javac', '-nowarn', '-Xlint:-options', '--release', '8', '-d', stubs, *src_stubs)
    src = [os.path.join(r, f) for r, _, fs in os.walk(os.path.join(ROOT, 'client/java'))
           for f in fs if f.endswith('.java')]
    # the server every copy of the APK connects to by default (client/server.txt or --server)
    host, port = DEFAULT_SERVER.rsplit(':', 1) if ':' in DEFAULT_SERVER else (DEFAULT_SERVER, '7777')
    gen = os.path.join(jb, 'gen')
    os.makedirs(gen)
    with open(os.path.join(gen, 'Defaults.java'), 'w', encoding='utf-8') as f:
        f.write('package com.gta3mp;\nfinal class Defaults {\n'
                f'    static final String HOST = "{host.strip()}";\n'
                f'    static final int PORT = {int(port)};\n}}\n')
    src.append(os.path.join(gen, 'Defaults.java'))
    run('javac', '-Xlint:-options', '--release', '8', '-encoding', 'UTF-8', '-cp', stubs,
        '-d', classes, *src)
    cls = [os.path.join(r, f) for r, _, fs in os.walk(classes) for f in fs if f.endswith('.class')]
    java_home = os.path.dirname(os.path.dirname(os.path.realpath(shutil.which('java'))))
    java('com.android.tools.r8.D8', '--release', '--min-api', '21', '--lib', java_home,
         '--classpath', stubs, '--output', dex, *cls)
    return os.path.join(dex, 'classes.dex')


def lua_objects(cc, tag, extra=()):
    """compile the vendored Lua 5.4 (warnings off: third-party code)"""
    out = os.path.join(BUILD, 'lua-' + tag)
    os.makedirs(out, exist_ok=True)
    objs = []
    for f in sorted(os.listdir(os.path.join(ROOT, 'server/lua'))):
        if f.endswith('.c'):
            obj = os.path.join(out, f[:-2] + '.o')
            run(cc, '-O2', '-w', '-std=gnu99', *extra, '-c', os.path.join(ROOT, 'server/lua', f), '-o', obj)
            objs.append(obj)
    return objs


def add_gamemode(z, prefix):
    """gamemodes/rp (scripts + empty data dir) into a server package"""
    gm = os.path.join(ROOT, 'server/gamemodes')
    for root, _, files in os.walk(gm):
        for f in sorted(files):
            if f.endswith(('.lua.tmp',)) or (os.path.basename(root) == 'data' and f.endswith('.lua')):
                continue                       # never ship test/player data
            full = os.path.join(root, f)
            z.write(full, prefix + 'gamemodes/' + os.path.relpath(full, gm).replace(os.sep, '/'))


def build_windows_server(srv_src):
    """output/GTA3MP-Server-Windows-v<ver>.zip: gta3mp-server.exe, .bat launchers, RP game mode."""
    mingw = shutil.which('x86_64-w64-mingw32-gcc')
    if not mingw:
        print('  (x86_64-w64-mingw32-gcc not found: skipping the Windows server)')
        return
    exe = os.path.join(BUILD, 'gta3mp-server.exe')
    run(mingw, '-O2', '-Wall', '-Wextra', '-Werror', '-std=c11', '-static', '-s',
        f'-DGTA3MP_VERSION="{VERSION_NAME}"', '-o', exe,
        *srv_src, *lua_objects(mingw, 'win'), '-lws2_32')
    zpath = os.path.join(OUT, f'GTA3MP-Server-Windows-v{VERSION_NAME}.zip')
    wdir = os.path.join(ROOT, 'server/windows')
    with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
        z.write(exe, 'GTA3MP-Server/gta3mp-server.exe')
        for f in sorted(os.listdir(wdir)):
            z.write(os.path.join(wdir, f), 'GTA3MP-Server/' + f)
        add_gamemode(z, 'GTA3MP-Server/')
    print(f'  {zpath}')


def verify_signature(out_apk):
    print('-- verifying')
    vdir = os.path.join(BUILD, 'verify')
    os.makedirs(vdir, exist_ok=True)
    cp = os.path.join(CACHE, 'apksig-8.5.2.jar')
    run('javac', '-Xlint:-options', '-cp', cp, '-d', vdir, os.path.join(ROOT, 'tools/verify/VerifyApk.java'))
    r = run('java', '-cp', cp + os.pathsep + vdir, 'VerifyApk', out_apk, capture_output=True, text=True,
            check=False)
    print('  ' + r.stdout.strip().replace('\n', '\n  '))
    if r.returncode != 0 or 'cert_sha256=' + fetch_tools.TESTKEY_CERT_SHA256 not in r.stdout:
        sys.exit('signature verification failed')


def main():
    args = sys.argv[1:]
    variant = 'full'
    suffix = ''
    rus_apk = None
    if '--rus' in args:                          # take only the Russian translation from this APK
        i = args.index('--rus')
        rus_apk = args[i + 1]
        del args[i:i + 2]
        suffix = '-RUS'
    global DEFAULT_SERVER
    if '--server' in args:                       # host[:port] baked in as the default server
        i = args.index('--server')
        DEFAULT_SERVER = args[i + 1]
        del args[i:i + 2]
    if '--suffix' in args:                       # e.g. --suffix RUS for the translated base APK
        i = args.index('--suffix')
        suffix = '-' + args[i + 1]
        del args[i:i + 2]
    if '--variant' in args:
        i = args.index('--variant')
        variant = args[i + 1] if i + 1 < len(args) else ''
        del args[i:i + 2]
    if len(args) != 1 or not os.path.isfile(args[0]) or variant not in VARIANTS:
        sys.exit(__doc__ + '\nvariants: ' + ', '.join(f'{k} ({v})' for k, v in VARIANTS.items()))
    src_apk = args[0]
    print(f'-- variant: {variant}: {VARIANTS[variant]}')
    print(f'== GTA3MP {VERSION_NAME}')
    fetch_tools.main()
    ndk = fetch_tools.find_ndk()

    shutil.rmtree(BUILD, ignore_errors=True)
    os.makedirs(BUILD)
    os.makedirs(OUT, exist_ok=True)
    tree = os.path.join(BUILD, 'apk')

    print('-- unpacking', src_apk)
    with zipfile.ZipFile(src_apk) as z:
        z.extractall(tree)
    if rus_apk:
        # The translated APK keeps its game data elsewhere (fastman92 launcher), so only
        # the translation goes into the user's APK: Russian text in the French slot,
        # the Cyrillic font and the libR1 with its font width / language tables.
        print('-- adding the Russian translation from', rus_apk)
        with zipfile.ZipFile(rus_apk) as z:
            for n in RUS_FILES:
                dst = os.path.join(tree, n)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, 'wb') as f:
                    f.write(z.read(n))
    libr1 = os.path.join(tree, 'lib/arm64-v8a/libR1.so')
    if not os.path.isfile(libr1):
        sys.exit('lib/arm64-v8a/libR1.so not found: GTA III v1.9 arm64 APK required')
    h = sha256(libr1)
    if h not in (KNOWN_LIBR1_SHA256, KNOWN_LIBR1_RUS_SHA256):
        print(f'WARNING: libR1.so sha256 {h} differs from the supported v1.9 build;\n'
              '         structure offsets may be wrong.')
    if os.path.exists(os.path.join(tree, 'classes2.dex')):
        sys.exit('APK already has classes2.dex (already patched?)')
    for f in os.listdir(os.path.join(tree, 'META-INF')):
        if apksign._is_sig_file('META-INF/' + f):
            os.unlink(os.path.join(tree, 'META-INF', f))

    if variant in ('resign', 'no32'):
        if variant == 'no32':
            shutil.rmtree(os.path.join(tree, 'lib/armeabi-v7a'), ignore_errors=True)
        out_apk = os.path.join(OUT, f'GTA3MP-test-{variant}.apk')
        apksign.build_and_sign(tree, out_apk, os.path.join(CACHE, 'testkey.key.pem'),
                               os.path.join(CACHE, 'testkey.x509.pem'))
        verify_signature(out_apk)
        print(f'\nOK: {out_apk}')
        return

    print('-- patching classes.dex')
    smali_dir = os.path.join(BUILD, 'smali')
    java('com.android.tools.smali.baksmali.Main', 'd', os.path.join(tree, 'classes.dex'), '-o', smali_dir)
    patch_smali(os.path.join(smali_dir, 'com/rockstar/gta3/GTA3.smali'))
    java('com.android.tools.smali.smali.Main', 'a', smali_dir, '-o', os.path.join(tree, 'classes.dex'))

    print('-- building classes2.dex (com.gta3mp.MP)')
    shutil.copy(build_java(), os.path.join(tree, 'classes2.dex'))

    print('-- menu art (client/branding/menu_bg.jpg)')
    add_menu_art(tree)

    # optional data mods (game data, never in git): client/assets/gta3mp/{handling.cfg,carcols.dat}
    if os.path.isdir(os.path.join(ROOT, 'client/assets')):
        print('-- adding data mods from client/assets (driving handling, car colours)')
        shutil.copytree(os.path.join(ROOT, 'client/assets'), os.path.join(tree, 'assets'), dirs_exist_ok=True)

    print('-- building libgta3mp.so')
    so = build_native(ndk, ['-DGTA3MP_NO_HOOKS'] if variant == 'nohooks' else [])
    shutil.copy(so, os.path.join(tree, 'lib/arm64-v8a/libgta3mp.so'))
    shutil.rmtree(os.path.join(tree, 'lib/armeabi-v7a'), ignore_errors=True)

    print('-- signing')
    out_apk = os.path.join(OUT, f'GTA3MP-v{VERSION_NAME}{suffix}.apk' if variant == 'full'
                           else f'GTA3MP-test-{variant}.apk')
    apksign.build_and_sign(tree, out_apk, os.path.join(CACHE, 'testkey.key.pem'),
                           os.path.join(CACHE, 'testkey.x509.pem'))

    verify_signature(out_apk)
    with zipfile.ZipFile(out_apk) as z:
        names = set(z.namelist())
        assert z.testzip() is None
        for need in ('classes.dex', 'classes2.dex', 'lib/arm64-v8a/libR1.so', 'lib/arm64-v8a/libgta3mp.so'):
            assert need in names, need
        dex = z.read('classes.dex')
        assert b'loadNative' in dex and b'Lcom/gta3mp/MP;' in dex, 'smali patch missing'
    needed = subprocess.check_output(['readelf', '-d', so], text=True)
    libs = sorted(re.findall(r'Shared library: \[(.+?)\]', needed))
    assert libs == ['libc.so', 'libdl.so', 'liblog.so', 'libm.so'], libs

    if variant != 'full':
        print(f'\nOK: {out_apk}')
        return

    print('-- building server')
    srv_src = [os.path.join(ROOT, 'server/gta3mp_server.c'), os.path.join(ROOT, 'server/upnp.c'),
               os.path.join(ROOT, 'server/script.c')]
    run('cc', '-O2', '-Wall', '-Wextra', '-Werror', '-std=c11', '-D_DEFAULT_SOURCE',
        f'-DGTA3MP_VERSION="{VERSION_NAME}"', '-o',
        os.path.join(OUT, 'gta3mp-server'), *srv_src, *lua_objects('cc', 'linux', ['-DLUA_USE_POSIX']),
        '-lm', '-lpthread')
    with zipfile.ZipFile(os.path.join(OUT, f'GTA3MP-Server-Linux-v{VERSION_NAME}.zip'), 'w',
                         zipfile.ZIP_DEFLATED) as z:
        info = zipfile.ZipInfo('GTA3MP-Server/gta3mp-server')
        info.external_attr = 0o755 << 16
        with open(os.path.join(OUT, 'gta3mp-server'), 'rb') as f:
            z.writestr(info, f.read(), zipfile.ZIP_DEFLATED)
        add_gamemode(z, 'GTA3MP-Server/')
    build_windows_server(srv_src)

    print(f'\nOK: {out_apk} ({os.path.getsize(out_apk) // 1024} KiB)')


if __name__ == '__main__':
    main()
