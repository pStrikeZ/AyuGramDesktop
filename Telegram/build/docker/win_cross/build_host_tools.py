#!/usr/bin/env python3
"""Build Linux-native Qt-6.12.0-host and host_codegen inside the win_cross container."""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

QT_VERSION = os.environ.get('QT_VERSION', '6.12.0')
CACHE_DIR = Path(os.environ.get('WIN_CROSS_CACHE', '/cache'))
REPO_ROOT = Path('/work/tdesktop')
JOBS = int(os.environ.get('WIN_CROSS_HOST_JOBS', '4'))

SRC_QT = CACHE_DIR / 'src' / f'qt_{QT_VERSION}'
HOST_ROOT = CACHE_DIR / 'host'
HOST_QT_PREFIX = HOST_ROOT / f'Qt-{QT_VERSION}-host'
HOST_QT_BUILD = HOST_ROOT / f'build-qt-{QT_VERSION}'
HOST_CODEGEN_DIR = HOST_ROOT / 'host_codegen'


def run(cmd, cwd=None, env=None):
    print(f'[host_tools] $ {" ".join(str(c) for c in cmd)}', flush=True)
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def ensure_qt_source():
    if (HOST_QT_PREFIX / '.installed_v1').exists():
        print(f'[host_tools] Host Qt already installed, skipping source fetch')
        return
    stamp = SRC_QT / '.fetched_v1'
    if stamp.exists():
        print(f'[host_tools] Using cached Qt {QT_VERSION} sources at {SRC_QT}')
        return
    SRC_QT.parent.mkdir(parents=True, exist_ok=True)
    if SRC_QT.exists():
        shutil.rmtree(SRC_QT)
    run([
        'git', 'clone', '-b', f'v{QT_VERSION}', '--depth=1',
        'https://github.com/qt/qt5.git', str(SRC_QT),
    ])
    run([
        'git', 'submodule', 'update', '--init', '--recursive', '--depth=1',
        'qtbase', 'qtimageformats', 'qtshadertools', 'qtsvg',
    ], cwd=SRC_QT)
    stamp.write_text('ok\n', encoding='utf-8')


def build_host_qt():
    stamp = HOST_QT_PREFIX / '.installed_v1'
    if stamp.exists():
        print(f'[host_tools] Using cached host Qt at {HOST_QT_PREFIX}')
        return
    HOST_QT_BUILD.mkdir(parents=True, exist_ok=True)
    # Build minimal Linux-native Qt 6 host tools (moc, rcc, qsb) + Core/Gui/Svg for host_codegen.
    run([
        'cmake',
        '-S', str(SRC_QT),
        '-B', str(HOST_QT_BUILD),
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        f'-DCMAKE_INSTALL_PREFIX={HOST_QT_PREFIX}',
        '-DBUILD_SHARED_LIBS=OFF',
        '-DQT_BUILD_EXAMPLES=OFF',
        '-DQT_BUILD_TESTS=OFF',
        '-DFEATURE_cxx20=ON',
        '-DFEATURE_openssl=OFF',
        '-DFEATURE_dbus=OFF',
        '-DFEATURE_icu=OFF',
        '-DFEATURE_sql=OFF',
        '-DFEATURE_network=OFF',
        '-DFEATURE_widgets=OFF',
        '-DFEATURE_printsupport=OFF',
        '-DFEATURE_testlib=OFF',
        '-DFEATURE_concurrent=OFF',
        '-DFEATURE_xml=OFF',
        '-DFEATURE_opengl=OFF',
        '-DFEATURE_xcb=OFF',
        '-DFEATURE_system_zlib=ON',
        '-DFEATURE_system_png=ON',
        '-DFEATURE_system_jpeg=ON',
        '-DCMAKE_JOB_POOLS=compile=' + str(JOBS) + ';link=1',
        '-DCMAKE_JOB_POOL_COMPILE=compile',
        '-DCMAKE_JOB_POOL_LINK=link',
    ])
    run(['cmake', '--build', str(HOST_QT_BUILD), '--parallel', str(JOBS)])
    run(['cmake', '--install', str(HOST_QT_BUILD)])
    stamp.write_text('ok\n', encoding='utf-8')


def build_host_codegen():
    stamp = HOST_CODEGEN_DIR / '.built_v1'
    if stamp.exists():
        print(f'[host_tools] Using cached host_codegen at {HOST_CODEGEN_DIR}')
        return
    HOST_CODEGEN_DIR.mkdir(parents=True, exist_ok=True)
    run([
        'cmake',
        '-S', str(REPO_ROOT / 'Telegram' / 'cmake' / 'host_codegen'),
        '-B', str(HOST_CODEGEN_DIR),
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Release',
        f'-DDESKTOP_APP_CODEGEN_SOURCE_DIR={REPO_ROOT / "Telegram" / "codegen"}',
        f'-DDESKTOP_APP_HOST_QT_PATH={HOST_QT_PREFIX}',
    ])
    run(['cmake', '--build', str(HOST_CODEGEN_DIR), '--parallel', str(JOBS)])
    run([
        'g++', '-O2', '-std=c++11', '-w',
        str(REPO_ROOT / 'Telegram/ThirdParty/zxcvbn/dict-generate.cpp'),
        '-o', str(HOST_CODEGEN_DIR / 'zxcvbn_dictgen'),
    ])
    run([
        'g++', '-O2', '-std=c++20',
        f'-I{REPO_ROOT / "Telegram/SourceFiles"}',
        str(REPO_ROOT / 'Telegram/SourceFiles/_other/zxcvbn_translit.cpp'),
        str(REPO_ROOT / 'Telegram/SourceFiles/ui/passcode_strength_translit.cpp'),
        '-o', str(HOST_CODEGEN_DIR / 'zxcvbn_translit'),
    ])
    stamp.write_text('ok\n', encoding='utf-8')


def verify():
    for tool in ['moc', 'rcc', 'qsb']:
        cand = HOST_QT_PREFIX / 'libexec' / tool
        if not cand.exists():
            cand = HOST_QT_PREFIX / 'bin' / tool
        assert cand.exists(), f'Missing host Qt tool: {tool}'
        run([str(cand), '-v'])
    for tool in ['codegen_emoji', 'codegen_lang', 'codegen_style']:
        exe = HOST_CODEGEN_DIR / tool
        assert exe.exists(), f'Missing host codegen: {exe}'
        # codegen_* prints usage and exits non-zero with no args; just verify ELF runs.
        res = subprocess.run([str(exe)], capture_output=True, text=True)
        print(f'[host_tools] Verified {tool} (exit={res.returncode})')


def prune():
    for path in [HOST_QT_BUILD, HOST_CODEGEN_DIR / 'CMakeFiles']:
        if path.exists():
            print(f'[host_tools] Pruning {path}', flush=True)
            shutil.rmtree(path)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--prune', action='store_true', help='Remove intermediate build directories after install')
    args = parser.parse_args()
    ensure_qt_source()
    build_host_qt()
    build_host_codegen()
    verify()
    if args.prune:
        prune()
    print('[host_tools] Phase 1 complete!')


if __name__ == '__main__':
    sys.exit(main())
