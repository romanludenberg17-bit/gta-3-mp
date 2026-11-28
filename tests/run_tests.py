#!/usr/bin/env python3
"""Builds and runs the host-side tests (Linux, gcc):
  test_net     - server + 3 bots through shared/mpnet.c
  test_bot     - server -bot mode (single-phone testing)
  test_client  - client glue (client/native/main.c) against a fake game
  test_upnp    - server -upnp against a fake router
  (with --windows: the same network tests against gta3mp-server.exe under wine)
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.join(ROOT, 'build', 'tests')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import fetch_tools  # noqa: E402


def sh(*cmd):
    subprocess.run(list(cmd), check=True)


def main():
    os.makedirs(B, exist_ok=True)
    t = lambda *p: os.path.join(ROOT, *p)
    o = lambda n: os.path.join(B, n)
    san = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-g', '-O1']
    sh('gcc', '-O2', '-Wall', '-Wextra', '-Werror', '-std=c11', '-o', o('gta3mp-server'),
       t('server/gta3mp_server.c'), t('server/upnp.c'), '-lm', '-lpthread')
    sh('gcc', *san, '-Wall', '-Wextra', '-std=c11', '-o', o('test_bot'), t('tests/test_bot.c'),
       t('shared/mpnet.c'), '-lpthread', '-lm')
    sh('gcc', *san, '-Wall', '-Wextra', '-std=c11', '-o', o('test_net'), t('tests/test_net.c'),
       t('shared/mpnet.c'), '-lpthread')
    sh('gcc', '-shared', '-fPIC', '-O1', '-Wl,-z,now,-z,relro', '-o', o('libfake_r1.so'),
       t('tests/fake_r1.c'))
    ndk = fetch_tools.find_ndk()
    if not ndk:
        sys.exit('NDK needed for <jni.h> (run tools/fetch_tools.py --ndk)')
    jni_inc = os.path.join(ndk, 'toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include')
    sh('gcc', *san, '-Wall', '-Wextra', '-Wno-unused-function', '-std=gnu11',
       '-DGTA3MP_JUMP_SLOT=7', '-DGTA3MP_VERSION="test"',
       '-I', t('tests/shim'), '-idirafter', jni_inc, '-o', o('test_client'),
       t('tests/test_client.c'), t('client/native/crash.c'), t('shared/mpnet.c'), '-ldl', '-lm',
       '-lpthread')
    ok = True
    for cmd in ([o('test_net'), o('gta3mp-server')],
                [o('test_bot'), o('gta3mp-server')],
                [o('test_client'), o('gta3mp-server'), o('libfake_r1.so')],
                [sys.executable, t('tests/test_upnp.py'), o('gta3mp-server')]):
        print('==', os.path.basename(cmd[0]))
        ok &= subprocess.run(cmd).returncode == 0
    if '--windows' in sys.argv:
        sh('x86_64-w64-mingw32-gcc', '-O2', '-Wall', '-Wextra', '-Werror', '-std=c11', '-static',
           '-o', o('gta3mp-server.exe'), t('server/gta3mp_server.c'), t('server/upnp.c'), '-lws2_32')
        wrap = o('gta3mp-server-wine.sh')
        with open(wrap, 'w') as f:
            f.write('#!/bin/sh\nexec wine64 "%s" "$@" 2>/dev/null\n' % o('gta3mp-server.exe'))
        os.chmod(wrap, 0o755)
        for cmd in ([o('test_net'), wrap], [o('test_bot'), wrap],
                    [sys.executable, t('tests/test_upnp.py'), wrap]):
            print('== (windows)', os.path.basename(cmd[-2] if cmd[0] == sys.executable else cmd[0]))
            ok &= subprocess.run(cmd).returncode == 0
    print('ALL TESTS PASSED' if ok else 'TESTS FAILED')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
