#!/usr/bin/env python3
"""Cross-build all Windows x64 / arm64 third-party dependencies on Linux inside Docker."""

import argparse
import hashlib
import inspect
import os
import shutil
import subprocess
import sys
from pathlib import Path

QT_VERSION = os.environ.get('QT_VERSION', '6.12.0')
CACHE_DIR = Path(os.environ.get('WIN_CROSS_CACHE', '/cache'))
XWIN_DIR = Path(os.environ.get('XWIN_DIR', '/cache/xwin'))
REPO_ROOT = Path('/work/tdesktop')
TOOLCHAIN = REPO_ROOT / 'Telegram/build/docker/win_cross/toolchain-win-clang-cl.cmake'
HOST_QT = CACHE_DIR / 'host' / f'Qt-{QT_VERSION}-host'

JOBS_LIGHT = int(os.environ.get('WIN_CROSS_JOBS_LIGHT', '6'))
JOBS_HEAVY = int(os.environ.get('WIN_CROSS_JOBS_HEAVY', '4'))
CARGO_JOBS = int(os.environ.get('WIN_CROSS_CARGO_JOBS', '3'))


class CrossCtx:
    def __init__(self, arch: str):
        assert arch in ('x64', 'arm64')
        self.arch = arch
        self.is_x64 = (arch == 'x64')
        self.is_arm64 = (arch == 'arm64')
        self.xwin_arch = 'x86_64' if self.is_x64 else 'aarch64'
        self.clang_target = 'x86_64-pc-windows-msvc' if self.is_x64 else 'aarch64-pc-windows-msvc'
        self.rust_target = self.clang_target
        self.special_target = 'win64' if self.is_x64 else 'winarm'
        self.win_arch_dir = 'x64' if self.is_x64 else 'ARM64'
        self.meson_cpu = 'x86_64' if self.is_x64 else 'aarch64'
        self.libs_dir = CACHE_DIR / 'libs' / arch
        self.local_dir = self.libs_dir / 'local'
        self.patches_dir = self.libs_dir / 'patches'
        self.stamps_dir = self.libs_dir / '.stamps'
        self.libs_dir.mkdir(parents=True, exist_ok=True)
        self.local_dir.mkdir(parents=True, exist_ok=True)
        self.stamps_dir.mkdir(parents=True, exist_ok=True)

    def xwin_include_flags(self):
        inc = [
            f'/imsvc{XWIN_DIR}/crt/include',
            f'/imsvc{XWIN_DIR}/sdk/include/ucrt',
            f'/imsvc{XWIN_DIR}/sdk/include/um',
            f'/imsvc{XWIN_DIR}/sdk/include/shared',
            f'/imsvc{XWIN_DIR}/sdk/include/winrt',
            f'/imsvc{XWIN_DIR}/sdk/include/cppwinrt',
        ]
        return [
            f'--target={self.clang_target}',
            '-Xclang', '-ivfsoverlay', '-Xclang', f'{XWIN_DIR}/vfs-overlay.yaml',
            '-Wno-unused-command-line-argument',
            '-Wno-microsoft-include',
        ] + inc

    def xwin_libpath_flags(self):
        return [
            f'/machine:{self.arch}',
            f'/libpath:{XWIN_DIR}/crt/lib/{self.xwin_arch}',
            f'/libpath:{XWIN_DIR}/sdk/lib/ucrt/{self.xwin_arch}',
            f'/libpath:{XWIN_DIR}/sdk/lib/um/{self.xwin_arch}',
        ]

    def cmake_base_args(self, heavy=False):
        jobs = JOBS_HEAVY if heavy else JOBS_LIGHT
        return [
            '-G', 'Ninja',
            '-DCMAKE_BUILD_TYPE=Release',
            f'-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}',
            f'-DWIN_CROSS_ARCH={self.arch}',
            f'-DXWIN_DIR={XWIN_DIR}',
            '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
            '-DCMAKE_CXX_SCAN_FOR_MODULES=OFF',
            f'-DCMAKE_JOB_POOLS=compile={jobs};link=1',
            '-DCMAKE_JOB_POOL_COMPILE=compile',
            '-DCMAKE_JOB_POOL_LINK=link',
        ]

    def meson_env(self):
        env = os.environ.copy()
        env['INCLUDE'] = ';'.join([
            f'{XWIN_DIR}/crt/include',
            f'{XWIN_DIR}/sdk/include/ucrt',
            f'{XWIN_DIR}/sdk/include/um',
            f'{XWIN_DIR}/sdk/include/shared',
        ])
        env['LIB'] = ';'.join([
            f'{XWIN_DIR}/crt/lib/{self.xwin_arch}',
            f'{XWIN_DIR}/sdk/lib/ucrt/{self.xwin_arch}',
            f'{XWIN_DIR}/sdk/lib/um/{self.xwin_arch}',
        ])
        return env

    def write_meson_cross_file(self, path: Path, extra_c_args=None, extra_cpp_args=None):
        c_args = self.xwin_include_flags() + (extra_c_args or [])
        cpp_args = self.xwin_include_flags() + (extra_cpp_args or [])
        link_args = self.xwin_libpath_flags()
        fmt = lambda lst: '[' + ', '.join(repr(x) for x in lst) + ']'
        content = f"""[binaries]
c = ['clang-cl', '--target={self.clang_target}']
cpp = ['clang-cl', '--target={self.clang_target}']
ar = 'llvm-lib'
c_ld = 'lld-link'
cpp_ld = 'lld-link'
windres = 'llvm-rc'
nasm = 'nasm'

[built-in options]
c_args = {fmt(c_args)}
cpp_args = {fmt(cpp_args)}
c_link_args = {fmt(link_args)}
cpp_link_args = {fmt(link_args)}

[host_machine]
system = 'windows'
cpu_family = '{self.meson_cpu}'
cpu = '{self.meson_cpu}'
endian = 'little'

[properties]
needs_exe_wrapper = true
"""
        path.write_text(content, encoding='utf-8')


def run(cmd, cwd=None, env=None, shell=False):
    if isinstance(cmd, list):
        print(f'[win_cross] $ {" ".join(str(c) for c in cmd)}', flush=True)
    else:
        print(f'[win_cross] $ {cmd}', flush=True)
    subprocess.run(cmd, cwd=cwd, env=env, shell=shell, check=True)


def clone_or_reset(dest: Path, url: str, ref: str = None, branch: str = None, recursive: bool = False):
    if dest.exists():
        shutil.rmtree(dest)
    cmd = ['git', 'clone']
    if recursive:
        cmd.append('--recursive')
    if branch and not ref:
        cmd += ['-b', branch, '--depth=1']
    elif branch:
        cmd += ['-b', branch]
    cmd += [url, str(dest)]
    run(cmd)
    if ref:
        run(['git', 'checkout', ref], cwd=dest)
        if recursive:
            run(['git', 'submodule', 'update', '--init', '--recursive'], cwd=dest)


def apply_patch_glob(repo_dir: Path, patch_dir: Path):
    for p in sorted(patch_dir.glob('*.patch')):
        run(['git', 'apply', '--ignore-whitespace', '-v', str(p)], cwd=repo_dir)


def stage_patches(ctx: CrossCtx):
    clone_or_reset(
        ctx.patches_dir,
        'https://github.com/desktop-app/patches.git',
        ref='cb0462cbe5e54f7db94d91a5986ecd32ce65943b',
    )


def stage_regex(ctx: CrossCtx):
    clone_or_reset(
        ctx.libs_dir / 'regex',
        'https://github.com/boostorg/regex.git',
        branch='boost-1.83.0',
    )


def stage_nv_codec_headers(ctx: CrossCtx):
    clone_or_reset(
        ctx.libs_dir / 'nv-codec-headers',
        'https://github.com/FFmpeg/nv-codec-headers.git',
        branch='n12.1.14.0',
    )


def stage_zlib(ctx: CrossCtx):
    d = ctx.libs_dir / 'zlib'
    clone_or_reset(d, 'https://github.com/madler/zlib.git', ref='e3dc0a85b7032e98380dec011bc8f2c2ee0d8fca')
    b = d / 'build-rel'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        '-DWIN_CROSS_EXTRA_C_FLAGS=/DZLIB_WINAPI',
        '-DZLIB_BUILD_SHARED=OFF',
        '-DZLIB_BUILD_TESTING=OFF',
        '-DZLIB_BUILD_MINIZIP=ON',
        '-DZLIB_MINIZIP_BUILD_SHARED=OFF',
        '-DZLIB_MINIZIP_BUILD_TESTING=OFF',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    # Place expected outputs: zlib/Release/libzs.lib, zlib/zconf.h, zlib/contrib/minizip/Release/libminizips.lib
    (d / 'Release').mkdir(exist_ok=True)
    for name in ['libzs.lib', 'zlibstatic.lib', 'zs.lib', 'z.lib']:
        cand = b / name
        if cand.exists():
            shutil.copy2(cand, d / 'Release' / 'libzs.lib')
            shutil.copy2(cand, d / 'Release' / 'zlibstatic.lib')
            break
    if (b / 'zconf.h').exists():
        shutil.copy2(b / 'zconf.h', d / 'zconf.h')
    mz_rel = d / 'contrib' / 'minizip' / 'Release'
    mz_rel.mkdir(parents=True, exist_ok=True)
    for cand in list((b / 'contrib' / 'minizip').glob('*minizip*.lib')) + list(b.glob('*minizip*.lib')):
        shutil.copy2(cand, mz_rel / 'libminizips.lib')
        break
    assert (d / 'Release' / 'libzs.lib').exists(), 'libzs.lib missing'
    assert (mz_rel / 'libminizips.lib').exists(), 'libminizips.lib missing'


def stage_mozjpeg(ctx: CrossCtx):
    d = ctx.libs_dir / 'mozjpeg'
    clone_or_reset(d, 'https://github.com/mozilla/mozjpeg.git', branch='v4.1.5')
    b = d / 'build-rel'
    extra = ['-DWITH_SIMD=OFF'] if ctx.is_arm64 else ['-DCMAKE_ASM_NASM_COMPILER=nasm', '-DCMAKE_ASM_NASM_OBJECT_FORMAT=win64']
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        f'-DCMAKE_INSTALL_PREFIX={ctx.local_dir}',
        '-DCMAKE_POLICY_VERSION_MINIMUM=3.5',
        '-DWITH_JPEG8=ON',
        '-DPNG_SUPPORTED=OFF',
        '-DENABLE_SHARED=OFF',
        *extra,
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    (d / 'Release').mkdir(exist_ok=True)
    shutil.copy2(b / 'jpeg-static.lib', d / 'Release' / 'jpeg-static.lib')
    for hdr in ['jconfig.h', 'jconfigint.h']:
        if (b / hdr).exists():
            shutil.copy2(b / hdr, d / hdr)


def stage_openssl3(ctx: CrossCtx):
    d = ctx.libs_dir / 'openssl3'
    clone_or_reset(d, 'https://github.com/openssl/openssl.git', branch='openssl-3.5.9')
    # Build OpenSSL static libs with clang-cl + llvm-lib using GNU Make (mingw64-style or custom target).
    # Simplest rock-solid way on Linux->Windows MSVC ABI: use OpenSSL's `Configure` with a custom
    # unix-makefile template targeting clang-cl + llvm-lib, OR perl Configure with CC=clang-cl.
    # OpenSSL 3.5 has built-in `VC-WIN64A` (nmake) which expects nmake; instead we generate a tiny
    # 99-line OpenSSL target config in Configurations/99-win-clang-cl.conf that uses unix-Makefile.tmpl
    # with clang-cl, llvm-lib, and MSVC defines!
    conf_dir = d / 'Configurations'
    xwin_inc = ' '.join(ctx.xwin_include_flags())
    if ctx.is_x64:
        asm_cfg = """
        asm_arch => 'x86_64',
        perlasm_scheme => 'nasm',
        as => 'nasm',
        asflags => '-f win64',
        bn_ops => 'SIXTY_FOUR_BIT',
        defines => add('WIN32_LEAN_AND_MEAN', 'L_ENDIAN', '_CRT_SECURE_NO_DEPRECATE', 'OPENSSL_SYS_WIN32'),
"""
        target_name = 'linux-win64-clang-cl'
        extra_conf = ['no-asm'] # Keep deterministic & fast first; nasm asm can be enabled after verifying
    else:
        asm_cfg = """
        bn_ops => 'SIXTY_FOUR_BIT',
        defines => add('WIN32_LEAN_AND_MEAN', 'L_ENDIAN', '_CRT_SECURE_NO_DEPRECATE', 'OPENSSL_SYS_WIN32'),
"""
        target_name = 'linux-winarm64-clang-cl'
        extra_conf = ['no-asm']

    (conf_dir / '99-win-clang-cl.conf').write_text(f"""
my %targets = (
    "{target_name}" => {{
        inherit_from => [ "BASE_unix" ],
        CC => "clang-cl",
        CFLAGS => "/nologo /O2 /MT /W0 {xwin_inc}",
        cflags => "",
        coutflag => "/Fo",
        defines => [ "WIN32", "_WINDOWS", "WIN32_LEAN_AND_MEAN", "UNICODE", "_UNICODE", "L_ENDIAN", "OPENSSL_SYS_WIN32", "_CRT_SECURE_NO_DEPRECATE" ],
        includes => [],
        lib_cppflags => "",
        thread_scheme => "winthreads",
        sys_id => "WIN64",
        AR => "llvm-ar",
        ARFLAGS => "rcs",
        RANLIB => "llvm-ranlib",
        obj_extension => ".obj",
        lib_extension => ".lib",
        exe_extension => ".exe",
        shared_extension => ".dll",
        dso_scheme => "win32",
        bn_ops => "SIXTY_FOUR_BIT",
    }},
);
""", encoding='utf-8')
    run([
        'perl', 'Configure', target_name,
        'no-shared', 'no-tests', 'no-apps', 'no-docs', 'no-dso', 'no-engine',
        '--openssldir=/usr/local/ssl',
        *extra_conf,
    ], cwd=d)
    run(['make', f'-j{JOBS_LIGHT}', 'build_libs'], cwd=d)
    out = d / 'out'
    out.mkdir(exist_ok=True)
    shutil.copy2(d / 'libcrypto.lib', out / 'libcrypto.lib')
    shutil.copy2(d / 'libssl.lib', out / 'libssl.lib')


def stage_opus(ctx: CrossCtx):
    d = ctx.libs_dir / 'opus'
    clone_or_reset(d, 'https://github.com/xiph/opus.git', branch='v1.5.2')
    b = d / 'out'
    extra = ['-DOPUS_X86_MAY_HAVE_SSE4_1=OFF', '-DOPUS_X86_MAY_HAVE_AVX2=OFF'] if ctx.is_x64 else []
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        f'-DCMAKE_INSTALL_PREFIX={ctx.local_dir}',
        '-DOPUS_STATIC_RUNTIME=ON',
        '-DBUILD_SHARED_LIBS=OFF',
        '-DOPUS_BUILD_TESTING=OFF',
        '-DOPUS_BUILD_PROGRAMS=OFF',
        *extra,
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    run(['cmake', '--install', str(b)])
    (b / 'Release').mkdir(exist_ok=True)
    shutil.copy2(b / 'opus.lib', b / 'Release' / 'opus.lib')


def stage_rnnoise(ctx: CrossCtx):
    d = ctx.libs_dir / 'rnnoise'
    clone_or_reset(d, 'https://github.com/desktop-app/rnnoise.git', ref='d8ea2b0')
    b = d / 'out'
    run(['cmake', '-S', str(d), '-B', str(b), *ctx.cmake_base_args()])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    (b / 'Release').mkdir(exist_ok=True)
    shutil.copy2(b / 'rnnoise.lib', b / 'Release' / 'rnnoise.lib')


def stage_dav1d(ctx: CrossCtx):
    d = ctx.libs_dir / 'dav1d'
    clone_or_reset(d, 'https://code.videolan.org/videolan/dav1d.git', branch='1.5.4')
    run(['git', 'apply', str(ctx.patches_dir / 'dav1d.patch')], cwd=d)
    cross_file = d / 'cross-file.txt'
    ctx.write_meson_cross_file(cross_file)
    b = d / 'builddir-release'
    extra = ['-Denable_asm=false'] if ctx.is_arm64 else []
    run([
        'meson', 'setup', str(b), str(d),
        '--cross-file', str(cross_file),
        '--prefix', str(ctx.local_dir),
        '--default-library=static',
        '--buildtype=release',
        '-Db_vscrt=mt',
        '-Denable_tools=false',
        '-Denable_tests=false',
        '-Denable_examples=false',
        *extra,
    ], env=ctx.meson_env())
    run(['meson', 'compile', '-C', str(b), '-j', str(JOBS_LIGHT)], env=ctx.meson_env())
    run(['meson', 'install', '-C', str(b)], env=ctx.meson_env())
    libdav = ctx.local_dir / 'lib' / 'libdav1d.a'
    if libdav.exists():
        shutil.copy2(libdav, ctx.local_dir / 'lib' / 'dav1d.lib')


def stage_openh264(ctx: CrossCtx):
    d = ctx.libs_dir / 'openh264'
    clone_or_reset(d, 'https://github.com/cisco/openh264.git', branch='v2.6.0')
    cross_file = d / 'cross-file.txt'
    ctx.write_meson_cross_file(cross_file)
    b = d / 'builddir-release'
    extra = []
    run([
        'meson', 'setup', str(b), str(d),
        '--cross-file', str(cross_file),
        '--prefix', str(ctx.local_dir),
        '--default-library=static',
        '--buildtype=release',
        '-Db_vscrt=mt',
        '-Dtests=disabled',
        *extra,
    ], env=ctx.meson_env())
    run(['meson', 'compile', '-C', str(b), '-j', str(JOBS_LIGHT)], env=ctx.meson_env())
    run(['meson', 'install', '-C', str(b)], env=ctx.meson_env())
    liboh = ctx.local_dir / 'lib' / 'libopenh264.a'
    if liboh.exists():
        shutil.copy2(liboh, ctx.local_dir / 'lib' / 'openh264.lib')
    if not (b / 'libopenh264.a').exists() and (b / 'openh264.lib').exists():
        shutil.copy2(b / 'openh264.lib', b / 'libopenh264.a')


def stage_libavif(ctx: CrossCtx):
    d = ctx.libs_dir / 'libavif'
    clone_or_reset(d, 'https://github.com/AOMediaCodec/libavif.git', branch='v1.4.2')
    b = d / 'build-rel'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        f'-DCMAKE_INSTALL_PREFIX={ctx.local_dir}',
        '-DBUILD_SHARED_LIBS=OFF',
        '-DAVIF_ENABLE_WERROR=OFF',
        '-DAVIF_CODEC_DAV1D=SYSTEM',
        f'-DDAV1D_INCLUDE_DIR={ctx.local_dir}/include',
        f'-DDAV1D_LIBRARY={ctx.local_dir}/lib/dav1d.lib',
        '-DAVIF_LIBYUV=OFF',
        '-DAVIF_BUILD_APPS=OFF',
        '-DAVIF_BUILD_TESTS=OFF',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    if not (b / 'avif.lib').exists() and (b / 'avif_internal.lib').exists():
        shutil.copy2(b / 'avif_internal.lib', b / 'avif.lib')
    run(['cmake', '--install', str(b)])
    (d / 'Release').mkdir(exist_ok=True)
    shutil.copy2(b / 'avif.lib', d / 'Release' / 'avif.lib')


def stage_libwebp(ctx: CrossCtx):
    d = ctx.libs_dir / 'libwebp'
    clone_or_reset(d, 'https://github.com/webmproject/libwebp.git', branch='v1.6.0')
    b = d / 'build-rel'
    extra = ['-DWEBP_ENABLE_SIMD=OFF'] if ctx.is_arm64 else []
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        '-DBUILD_SHARED_LIBS=OFF',
        '-DWEBP_BUILD_ANIM_UTILS=OFF',
        '-DWEBP_BUILD_CWEBP=OFF',
        '-DWEBP_BUILD_DWEBP=OFF',
        '-DWEBP_BUILD_GIF2WEBP=OFF',
        '-DWEBP_BUILD_IMG2WEBP=OFF',
        '-DWEBP_BUILD_VWEBP=OFF',
        '-DWEBP_BUILD_WEBPINFO=OFF',
        '-DWEBP_BUILD_LIBWEBPMUX=ON',
        '-DWEBP_BUILD_WEBPMUX=OFF',
        '-DWEBP_BUILD_EXTRAS=OFF',
        *extra,
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    out_lib = d / 'out' / 'release-static' / ctx.win_arch_dir / 'lib'
    out_lib.mkdir(parents=True, exist_ok=True)
    # Also populate x86 fallback path for upstream cmake/external/qt/package.cmake line 39
    x86_lib = d / 'out' / 'release-static' / 'x86' / 'lib'
    x86_lib.mkdir(parents=True, exist_ok=True)
    # Merge sharpyuv into libwebp.lib to match upstream MSVC nmake libwebp layout.
    webp_cand = b / 'libwebp.lib'
    if not webp_cand.exists():
        webp_cand = b / 'webp.lib'
    sharpyuv_cand = b / 'libsharpyuv.lib'
    if not sharpyuv_cand.exists():
        sharpyuv_cand = b / 'sharpyuv.lib'
    if webp_cand.exists() and sharpyuv_cand.exists():
        merged = b / 'libwebp_merged.lib'
        run(['llvm-lib', f'/out:{merged}', str(webp_cand), str(sharpyuv_cand)])
        shutil.copy2(merged, webp_cand)
    mapping = {
        'libwebp.lib': ['webp.lib', 'libwebp.lib'],
        'libwebpdemux.lib': ['webpdemux.lib', 'libwebpdemux.lib'],
        'libwebpmux.lib': ['webpmux.lib', 'libwebpmux.lib'],
        'libsharpyuv.lib': ['sharpyuv.lib', 'libsharpyuv.lib'],
    }
    for src_name, dst_names in mapping.items():
        cand = b / src_name
        if not cand.exists():
            cand = b / src_name.replace('lib', '', 1)
        if cand.exists():
            for dn in dst_names:
                shutil.copy2(cand, out_lib / dn)
                shutil.copy2(cand, x86_lib / dn)


def stage_libjxl(ctx: CrossCtx):
    d = ctx.libs_dir / 'libjxl'
    clone_or_reset(d, 'https://github.com/libjxl/libjxl.git', branch='v0.12.0', recursive=True)
    run(['git', 'fetch', '--depth=1', 'origin', 'tag', 'v1.2.1'], cwd=d / 'third_party' / 'brotli')
    run(['git', 'checkout', 'v1.2.1'], cwd=d / 'third_party' / 'brotli')
    b = d / 'build-rel'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        f'-DCMAKE_INSTALL_PREFIX={ctx.local_dir}',
        '-DWIN_CROSS_EXTRA_C_FLAGS=/DJXL_STATIC_DEFINE /DJXL_THREADS_STATIC_DEFINE /DJXL_CMS_STATIC_DEFINE',
        '-DWIN_CROSS_EXTRA_CXX_FLAGS=/DJXL_STATIC_DEFINE /DJXL_THREADS_STATIC_DEFINE /DJXL_CMS_STATIC_DEFINE',
        '-DBUILD_SHARED_LIBS=OFF',
        '-DBUILD_TESTING=OFF',
        '-DJPEGXL_ENABLE_DEVTOOLS=OFF',
        '-DJPEGXL_ENABLE_TOOLS=OFF',
        '-DJPEGXL_ENABLE_DOXYGEN=OFF',
        '-DJPEGXL_ENABLE_MANPAGES=OFF',
        '-DJPEGXL_ENABLE_BENCHMARK=OFF',
        '-DJPEGXL_ENABLE_EXAMPLES=OFF',
        '-DJPEGXL_ENABLE_JNI=OFF',
        '-DJPEGXL_ENABLE_SJPEG=OFF',
        '-DJPEGXL_ENABLE_OPENEXR=OFF',
        '-DJPEGXL_ENABLE_SKCMS=ON',
        '-DJPEGXL_BUNDLE_SKCMS=ON',
        '-DJPEGXL_ENABLE_VIEWERS=OFF',
        '-DJPEGXL_ENABLE_TCMALLOC=OFF',
        '-DJPEGXL_ENABLE_PLUGINS=OFF',
        '-DJPEGXL_ENABLE_COVERAGE=OFF',
        '-DJPEGXL_WARNINGS_AS_ERRORS=OFF',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    run(['cmake', '--install', str(b)])
    for rel_sub, names in [
        ('lib', ['jxl.lib', 'jxl_cms.lib', 'jxl_threads.lib']),
        ('third_party/highway', ['hwy.lib']),
        ('third_party/brotli', ['brotlicommon.lib', 'brotlidec.lib', 'brotlienc.lib']),
    ]:
        dst_dir = d / rel_sub / 'Release'
        dst_dir.mkdir(parents=True, exist_ok=True)
        for name in names:
            src = b / rel_sub / name
            if src.exists():
                shutil.copy2(src, dst_dir / name)


def stage_liblcms2(ctx: CrossCtx):
    d = ctx.libs_dir / 'liblcms2'
    clone_or_reset(d, 'https://github.com/mm2/Little-CMS.git', branch='lcms2.16')
    meson_build = (d / 'meson.build').read_text(encoding='utf-8')
    (d / 'meson.build').write_text(
        '\n'.join(l for l in meson_build.splitlines() if "subdir('testbed')" not in l) + '\n',
        encoding='utf-8',
    )
    cross_file = d / 'cross-file.txt'
    ctx.write_meson_cross_file(cross_file)
    b = d / 'out' / 'Release'
    run([
        'meson', 'setup', str(b), str(d),
        '--cross-file', str(cross_file),
        '--default-library=static',
        '--buildtype=release',
        '-Db_vscrt=mt',
    ], env=ctx.meson_env())
    run(['meson', 'compile', '-C', str(b), '-j', str(JOBS_LIGHT)], env=ctx.meson_env())
    if not (b / 'src' / 'liblcms2.a').exists() and (b / 'src' / 'lcms2.lib').exists():
        shutil.copy2(b / 'src' / 'lcms2.lib', b / 'src' / 'liblcms2.a')


def stage_libvpx(ctx: CrossCtx):
    d = ctx.libs_dir / 'libvpx'
    clone_or_reset(d, 'https://github.com/webmproject/libvpx.git', ref='v1.14.1')
    apply_patch_glob(d, ctx.patches_dir / 'libvpx')
    # Build libvpx with clang-cl + llvm-lib using generic-gnu target (portable C / clang-cl)
    # or x86_64-win64-gcc style? Actually libvpx's configure supports `--target=generic-gnu`
    # cleanly with CC=clang (clang --target=*-pc-windows-msvc) + llvm-ar, producing valid COFF
    # objects that lld-link links seamlessly!
    b = d / 'build-rel'
    b.mkdir(exist_ok=True)
    xwin_inc_clang = ' '.join([
        f'--target={ctx.clang_target}',
        '-Xclang', '-ivfsoverlay', '-Xclang', f'{XWIN_DIR}/vfs-overlay.yaml',
        '-isystem', f'{XWIN_DIR}/crt/include',
        '-isystem', f'{XWIN_DIR}/sdk/include/ucrt',
        '-isystem', f'{XWIN_DIR}/sdk/include/um',
        '-isystem', f'{XWIN_DIR}/sdk/include/shared',
        '-D_MT', '-DWIN32', '-D_WINDOWS',
    ])
    env = os.environ.copy()
    ld_flags = (
        f'-fuse-ld=lld '
        f'-L{XWIN_DIR}/crt/lib/{ctx.xwin_arch} '
        f'-L{XWIN_DIR}/sdk/lib/ucrt/{ctx.xwin_arch} '
        f'-L{XWIN_DIR}/sdk/lib/um/{ctx.xwin_arch}'
    )
    env['CC'] = f'clang {xwin_inc_clang}'
    env['CXX'] = f'clang++ {xwin_inc_clang}'
    env['LDFLAGS'] = ld_flags
    env['AR'] = 'llvm-ar'
    env['LD'] = f'clang --target={ctx.clang_target} {ld_flags}'
    env['STRIP'] = 'true'
    env['NM'] = 'llvm-nm'
    vpx_target = 'generic-gnu'
    run([
        str(d / 'configure'),
        f'--target={vpx_target}',
        f'--prefix={ctx.local_dir}',
        '--disable-examples',
        '--disable-unit-tests',
        '--disable-tools',
        '--disable-docs',
        '--enable-vp8',
        '--enable-vp9',
        '--enable-vp9-highbitdepth',
        '--enable-static',
        '--disable-shared',
        '--extra-cxxflags=-std=c++17',
    ], cwd=b, env=env)
    run(['make', f'-j{JOBS_LIGHT}'], cwd=b, env=env)
    run(['make', 'install'], cwd=b, env=env)
    out_dir = ctx.local_dir / 'lib' / ctx.win_arch_dir
    out_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ctx.local_dir / 'lib' / 'libvpx.a', out_dir / 'vpxmt.lib')
    shutil.copy2(ctx.local_dir / 'lib' / 'libvpx.a', ctx.local_dir / 'lib' / 'vpx.lib')
    vpx_pc = ctx.local_dir / 'lib' / 'pkgconfig' / 'vpx.pc'
    if vpx_pc.exists():
        vpx_pc.write_text(vpx_pc.read_text(encoding='utf-8').replace(' -lm', ''), encoding='utf-8')


def stage_ffmpeg(ctx: CrossCtx):
    d = ctx.libs_dir / 'ffmpeg'
    clone_or_reset(d, 'https://github.com/FFmpeg/FFmpeg.git', ref='e22a4510c982b048945052bd6a503475014b7ba0')
    apply_patch_glob(d, ctx.patches_dir / 'ffmpeg')
    if (ctx.patches_dir / 'ffmpeg.patch').exists():
        run(['git', 'apply', str(ctx.patches_dir / 'ffmpeg.patch')], cwd=d)
    ff_arch = 'x86_64' if ctx.is_x64 else 'aarch64'
    xwin_inc = ' '.join(ctx.xwin_include_flags())
    xwin_lib = ' '.join(ctx.xwin_libpath_flags())
    extra_cflags = f'{xwin_inc} /MT -I{ctx.local_dir}/include -I{ctx.libs_dir}/nv-codec-headers/include -I{ctx.libs_dir}/dav1d/include -I{ctx.libs_dir}/opus/include'
    extra_ldflags = f'{xwin_lib} /libpath:{ctx.local_dir}/lib /libpath:{ctx.local_dir}/lib/{ctx.win_arch_dir}'
    env = os.environ.copy()
    env['PKG_CONFIG_PATH'] = f'{ctx.local_dir}/lib/pkgconfig'
    extra_asm = ['--disable-asm'] if ctx.is_arm64 else ['--x86asmexe=nasm']
    run([
        './configure',
        '--toolchain=msvc',
        '--cc=clang-cl',
        '--cxx=clang-cl',
        '--ld=lld-link',
        '--ar=llvm-ar',
        '--nm=llvm-nm',
        f'--arch={ff_arch}',
        '--target-os=win32',
        '--enable-cross-compile',
        f'--prefix={ctx.local_dir}',
        '--disable-programs',
        '--disable-doc',
        '--disable-debug',
        '--disable-shared',
        '--enable-static',
        '--disable-everything',
        '--enable-protocol=file',
        '--enable-libdav1d',
        '--enable-libopus',
        '--enable-libvpx',
        '--enable-libopenh264',
        '--enable-decoder=aac,aac_fixed,aac_latm,aasc,alac,flac,gif,h264,hevc,mp1,mp1float,mp2,mp2float,mp3,mp3adu,mp3adufloat,mp3float,mp3on4,mp3on4float,mpeg4,msmpeg4v2,msmpeg4v3,opus,pcm_alaw,pcm_f32be,pcm_f32le,pcm_f64be,pcm_f64le,pcm_lxf,pcm_mulaw,pcm_s16be,pcm_s16be_planar,pcm_s16le,pcm_s16le_planar,pcm_s24be,pcm_s24daud,pcm_s24le,pcm_s24le_planar,pcm_s32be,pcm_s32le,pcm_s32le_planar,pcm_s64be,pcm_s64le,pcm_s8,pcm_s8_planar,pcm_u16be,pcm_u16le,pcm_u24be,pcm_u24le,pcm_u32be,pcm_u32le,pcm_u8,vorbis,vp8,wavpack,wmalossless,wmapro,wmav1,wmav2,wmavoice,libdav1d,libvpx_vp8,libvpx_vp9,libopus,libopenh264',
        '--enable-encoder=aac,libopus,libopenh264,libvpx_vp9,pcm_s16le',
        '--enable-hwaccel=h264_d3d11va,h264_d3d11va2,h264_dxva2,hevc_d3d11va,hevc_d3d11va2,hevc_dxva2,vp9_d3d11va,vp9_d3d11va2,vp9_dxva2,av1_d3d11va,av1_d3d11va2,av1_dxva2',
        '--enable-parser=aac,aac_latm,flac,h264,hevc,mpeg4video,mpegaudio,opus,vorbis,vp8,vp9,av1',
        '--enable-demuxer=aac,flac,gif,h264,hevc,matroska,mov,mp3,ogg,wav,webm_dash_manifest',
        '--enable-muxer=mp4,ogg,opus,wav,webm',
        '--enable-filter=atempo,scale,format,aformat,aresample',
        '--enable-d3d11va',
        '--enable-dxva2',
        *extra_asm,
        f'--extra-cflags={extra_cflags}',
        f'--extra-ldflags={extra_ldflags}',
    ], cwd=d, env=env)
    comp_h = (d / 'config_components.h').read_text(encoding='utf-8')
    assert '#define CONFIG_LIBVPX_VP9_DECODER 1' in comp_h, 'FFmpeg disabled libvpx_vp9_decoder!'
    assert '#define CONFIG_LIBVPX_VP8_DECODER 1' in comp_h, 'FFmpeg disabled libvpx_vp8_decoder!'
    run(['make', f'-j{JOBS_LIGHT}'], cwd=d, env=env)
    run(['make', 'install'], cwd=d, env=env)
    # Ensure ffmpeg/libav*/av*.lib exist (FFmpeg --toolchain=msvc names them libav*.a or av*.lib)
    for lib in ['avfilter', 'avformat', 'avcodec', 'swresample', 'swscale', 'avutil']:
        sub = d / f'lib{lib}'
        target = sub / f'{lib}.lib'
        if not target.exists():
            for cand in [sub / f'lib{lib}.a', sub / f'lib{lib}.lib', ctx.local_dir / 'lib' / f'lib{lib}.a', ctx.local_dir / 'lib' / f'{lib}.lib']:
                if cand.exists():
                    shutil.copy2(cand, target)
                    break
        assert target.exists(), f'Missing {target}'


def stage_libheif(ctx: CrossCtx):
    d = ctx.libs_dir / 'libheif'
    clone_or_reset(d, 'https://github.com/strukturag/libheif.git', branch='v1.23.5')
    run(['git', 'apply', str(ctx.patches_dir / 'libheif.patch')], cwd=d)
    for sub in ['libheif/CMakeLists.txt', 'heifio/CMakeLists.txt']:
        p = d / sub
        if p.exists():
            p.write_text(p.read_text(encoding='utf-8').replace('HAVE_VISIBILITY', 'LIBHEIF_STATIC_BUILD'), encoding='utf-8')
    b = d / 'build-rel'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        f'-DCMAKE_INSTALL_PREFIX={ctx.local_dir}',
        '-DBUILD_SHARED_LIBS=OFF',
        '-DBUILD_DOCUMENTATION=OFF',
        '-DBUILD_TESTING=OFF',
        '-DENABLE_PLUGIN_LOADING=OFF',
        '-DWITH_LIBDE265=OFF',
        '-DWITH_FFMPEG_DECODER=ON',
        f'-DFFMPEG_ROOT={ctx.local_dir}',
        '-DWITH_X264=OFF',
        '-DWITH_OpenH264_DECODER=OFF',
        '-DWITH_SvtEnc=OFF',
        '-DWITH_SvtEnc_PLUGIN=OFF',
        '-DWITH_RAV1E=OFF',
        '-DWITH_RAV1E_PLUGIN=OFF',
        '-DWITH_LIBSHARPYUV=OFF',
        '-DCMAKE_DISABLE_FIND_PACKAGE_TIFF=TRUE',
        '-DCMAKE_DISABLE_FIND_PACKAGE_JPEG=TRUE',
        '-DCMAKE_DISABLE_FIND_PACKAGE_PNG=TRUE',
        '-DWITH_EXAMPLES=OFF',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    run(['cmake', '--install', str(b)])
    dst_dir = d / 'libheif' / 'Release'
    dst_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(b / 'libheif' / 'heif.lib', dst_dir / 'heif.lib')


def stage_openal(ctx: CrossCtx):
    d = ctx.libs_dir / 'openal-soft'
    clone_or_reset(d, 'https://github.com/telegramdesktop/openal-soft.git', ref='d9dc53ab10')
    opthelpers = d / 'common' / 'opthelpers.h'
    opthelpers.write_text(
        opthelpers.read_text(encoding='utf-8').replace(
            '#define NONBLOCKING [[clang::nonblocking]]',
            '#define NONBLOCKING',
        ),
        encoding='utf-8',
    )
    b = d / 'build'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(),
        '-DLIBTYPE:STRING=STATIC',
        '-DFORCE_STATIC_VCRT=ON',
        '-DALSOFT_UTILS=OFF',
        '-DALSOFT_EXAMPLES=OFF',
        '-DALSOFT_TESTS=OFF',
        '-DALSOFT_ENABLE_MODULES=OFF',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_LIGHT)])
    rel = b / 'RelWithDebInfo'
    rel.mkdir(exist_ok=True)
    shutil.copy2(b / 'OpenAL32.lib', rel / 'OpenAL32.lib')


def stage_qt6_windows7(ctx: CrossCtx):
    if not ctx.is_x64:
        return
    clone_or_reset(
        ctx.libs_dir / 'qt6_windows7',
        'https://github.com/desktop-app/qt6_windows7_patches.git',
        ref='fd8d5035b25bce04b849b6f87818ad3a2ba66c7d',
    )


def stage_tg_angle(ctx: CrossCtx):
    if not ctx.is_x64:
        return
    d = ctx.libs_dir / 'tg_angle'
    clone_or_reset(d, 'https://github.com/desktop-app/tg_angle.git', ref='9fd174a91e6155d1006c5f427366b23006f5d899')
    b = d / 'out'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(heavy=True),
        f'-DTG_ANGLE_SPECIAL_TARGET={ctx.special_target}',
        f'-DTG_ANGLE_ZLIB_INCLUDE_PATH={ctx.libs_dir}/zlib',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_HEAVY)])
    (b / 'Release').mkdir(exist_ok=True)
    shutil.copy2(b / 'tg_angle.lib', b / 'Release' / 'tg_angle.lib')


def stage_qt(ctx: CrossCtx):
    src_cache = CACHE_DIR / 'src' / f'qt_{QT_VERSION}'
    if not (src_cache / '.fetched_v1').exists():
        src_cache.parent.mkdir(parents=True, exist_ok=True)
        if src_cache.exists():
            shutil.rmtree(src_cache)
        run([
            'git', 'clone', '-b', f'v{QT_VERSION}', '--depth=1',
            'https://github.com/qt/qt5.git', str(src_cache),
        ])
        run([
            'git', 'submodule', 'update', '--init', '--recursive', '--depth=1',
            'qtbase', 'qtimageformats', 'qtshadertools', 'qtsvg',
        ], cwd=src_cache)
        (src_cache / '.fetched_v1').write_text('ok\n', encoding='utf-8')
    d = ctx.libs_dir / f'qt_{QT_VERSION}'
    patch_stamp = d / '.patched_v1'
    if not patch_stamp.exists():
        if d.exists():
            shutil.rmtree(d)
        shutil.copytree(src_cache, d, symlinks=True)
        if ctx.is_x64:
            apply_patch_glob(d / 'qtbase', ctx.libs_dir / 'qt6_windows7')
        apply_patch_glob(d / 'qtbase', ctx.patches_dir / f'qtbase_{QT_VERSION}')
        apply_patch_glob(d / 'qtsvg', ctx.patches_dir / f'qtsvg_{QT_VERSION}')
        patch_stamp.write_text('ok\n', encoding='utf-8')

    prefix = ctx.libs_dir / f'Qt-{QT_VERSION}'
    b = d / 'build-rel'
    if not (b / 'build.ninja').exists():
        if prefix.exists():
            shutil.rmtree(prefix)
        extra = []
        if ctx.is_x64:
            extra += [
                '-DFEATURE_trace=OFF',
                '-DFEATURE_egl=ON',
                f'-DCMAKE_PROJECT_QtBase_INCLUDE:FILEPATH={REPO_ROOT}/cmake/external/angle/qt.cmake',
                f'-DDESKTOP_APP_ANGLE_DIR:PATH={ctx.libs_dir}/tg_angle',
            ]
        run([
            'cmake', '-S', str(d), '-B', str(b),
            *ctx.cmake_base_args(heavy=True),
            f'-DCMAKE_INSTALL_PREFIX={prefix}',
            f'-DQT_HOST_PATH={HOST_QT}',
            '-DBUILD_SHARED_LIBS=OFF',
            '-DQT_BUILD_EXAMPLES=OFF',
            '-DQT_BUILD_TESTS=OFF',
            '-DFEATURE_cxx20=ON',
            '-DFEATURE_openssl=OFF',
            '-DFEATURE_dbus=OFF',
            '-DFEATURE_system_webp=ON',
            '-DFEATURE_system_zlib=ON',
            '-DFEATURE_system_jpeg=ON',
            '-DWIN_CROSS_EXTRA_C_FLAGS=/DZLIB_WINAPI',
            '-DWIN_CROSS_EXTRA_CXX_FLAGS=/DZLIB_WINAPI',
            '-DJPEG_FOUND=1',
            f'-DJPEG_INCLUDE_DIR={ctx.libs_dir}/mozjpeg',
            f'-DJPEG_LIBRARY_RELEASE={ctx.libs_dir}/mozjpeg/Release/jpeg-static.lib',
            '-DZLIB_FOUND=1',
            f'-DZLIB_INCLUDE_DIR={ctx.libs_dir}/zlib',
            f'-DZLIB_LIBRARY_RELEASE={ctx.libs_dir}/zlib/Release/libzs.lib',
            f'-DWebP_INCLUDE_DIR={ctx.libs_dir}/libwebp/src',
            f'-DWebP_demux_INCLUDE_DIR={ctx.libs_dir}/libwebp/src',
            f'-DWebP_mux_INCLUDE_DIR={ctx.libs_dir}/libwebp/src',
            f'-DWebP_LIBRARY={ctx.libs_dir}/libwebp/out/release-static/{ctx.win_arch_dir}/lib/webp.lib',
            f'-DWebP_demux_LIBRARY={ctx.libs_dir}/libwebp/out/release-static/{ctx.win_arch_dir}/lib/webpdemux.lib',
            f'-DWebP_mux_LIBRARY={ctx.libs_dir}/libwebp/out/release-static/{ctx.win_arch_dir}/lib/webpmux.lib',
            '-DLCMS2_FOUND=1',
            f'-DLCMS2_INCLUDE_DIR={ctx.libs_dir}/liblcms2/include',
            f'-DLCMS2_LIBRARIES={ctx.libs_dir}/liblcms2/out/Release/src/liblcms2.a',
            *extra,
        ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_HEAVY)])
    run(['cmake', '--install', str(b)])
    ql1 = prefix / 'include' / 'QtCore' / 'qlatin1stringview.h'
    if ql1.exists():
        txt = ql1.read_text(encoding='utf-8')
        needle = 'constexpr QLatin1String(const char *s, qsizetype sz) noexcept : m_size(sz), m_data(s) {}'
        extra_ctor = needle + '\n    constexpr QLatin1String(const char *s, int sz) noexcept : m_size(sz), m_data(s) {}'
        if needle in txt and 'const char *s, int sz' not in txt:
            ql1.write_text(txt.replace(needle, extra_ctor, 1), encoding='utf-8')


def stage_tg_owt(ctx: CrossCtx):
    d = ctx.libs_dir / 'tg_owt'
    clone_or_reset(d, 'https://github.com/desktop-app/tg_owt.git', ref='6ead2b16525ec47a88c5fabce5169c5267577df7', recursive=True)
    b = d / 'out' / 'Release'
    run([
        'cmake', '-S', str(d), '-B', str(b),
        *ctx.cmake_base_args(heavy=True),
        '-DTG_OWT_BUILD_AUDIO_BACKENDS=OFF',
        '-DTG_OWT_USE_PIPEWIRE=OFF',
        '-DTG_OWT_USE_X11=OFF',
        f'-DTG_OWT_SPECIAL_TARGET={ctx.special_target}',
        f'-DTG_OWT_LIBJPEG_INCLUDE_PATH={ctx.libs_dir}/mozjpeg',
        f'-DTG_OWT_OPENSSL_INCLUDE_PATH={ctx.libs_dir}/openssl3/include',
        f'-DTG_OWT_OPUS_INCLUDE_PATH={ctx.local_dir}/include/opus',
        f'-DTG_OWT_LIBVPX_INCLUDE_PATH={ctx.local_dir}/include',
        f'-DTG_OWT_OPENH264_INCLUDE_PATH={ctx.local_dir}/include',
        f'-DTG_OWT_FFMPEG_INCLUDE_PATH={ctx.libs_dir}/ffmpeg',
        f'-DTG_OWT_DAV1D_INCLUDE_PATH={ctx.local_dir}/include',
    ])
    run(['cmake', '--build', str(b), '--parallel', str(JOBS_HEAVY)])


def stage_tde2e(ctx: CrossCtx):
    d = ctx.libs_dir / 'tde2e'
    host_b = d / 'out' / 'host'
    if not (host_b / '.done_v1').exists():
        clone_or_reset(d, 'https://github.com/tdlib/td.git', ref='51743df')
        # 1. Host source generation on Linux
        run([
            'cmake', '-S', str(d), '-B', str(host_b), '-G', 'Ninja',
            '-DCMAKE_BUILD_TYPE=Release',
            '-DTD_GENERATE_SOURCE_FILES=ON',
        ])
        run(['cmake', '--build', str(host_b), '--target', 'prepare_cross_compiling', '--parallel', str(JOBS_LIGHT)])
        (host_b / '.done_v1').write_text('ok\n', encoding='utf-8')
    # 2. Cross-compile target libraries
    rel_b = d / 'out' / 'Release'
    if rel_b.exists():
        shutil.rmtree(rel_b)
    run([
        'cmake', '-S', str(d), '-B', str(rel_b),
        *ctx.cmake_base_args(heavy=True),
        '-DHAVE_STD17=ON',
        '-DOPENSSL_FOUND=1',
        f'-DOPENSSL_INCLUDE_DIR={ctx.libs_dir}/openssl3/include',
        f'-DOPENSSL_CRYPTO_LIBRARY={ctx.libs_dir}/openssl3/out/libcrypto.lib',
        f'-DOPENSSL_SSL_LIBRARY={ctx.libs_dir}/openssl3/out/libssl.lib',
        '-DZLIB_FOUND=1',
        f'-DZLIB_INCLUDE_DIR={ctx.libs_dir}/zlib',
        f'-DZLIB_LIBRARIES={ctx.libs_dir}/zlib/Release/libzs.lib',
        '-DWIN_CROSS_EXTRA_C_FLAGS=/DZLIB_WINAPI /MT',
        '-DWIN_CROSS_EXTRA_CXX_FLAGS=/DZLIB_WINAPI /MT',
        '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW',
        '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
        '-DTD_E2E_ONLY=ON',
    ])
    run(['cmake', '--build', str(rel_b), '--parallel', str(JOBS_HEAVY)])
    for sub in ['tde2e', 'tdutils']:
        src = rel_b / sub / f'{sub}.lib'
        dst_dir = rel_b / sub / 'Release'
        dst_dir.mkdir(parents=True, exist_ok=True)
        if src.exists():
            shutil.copy2(src, dst_dir / f'{sub}.lib')


def stage_tdesktop_rust(ctx: CrossCtx):
    # Fetch the 6 Rust dependency sources
    pins = [
        ('tlottie', 'https://github.com/dkaraush/tlottie.git', '92df98dc209bc39b1e567ec74a8c86a0af5239de'),
        ('wallet-engine', 'https://github.com/i582/wallet-engine.git', 'e59e0d89d7ee90c388bf36e3334c5b276f396697'),
        ('tinyasr', 'https://github.com/dkaraush/tinyasr.git', 'e034289132667fa8e87dd8d474a4dc59d447b2dc'),
        ('tinylid', 'https://github.com/dkaraush/tinylid.git', 'dc720ee2289ff0cbf95959a888294be1b928ac072'),
        ('tmath', 'https://github.com/desktop-app/tmath.git', '07d318749f99f6fb876d94191fb816595eb32eb3'),
        ('tmarkdown', 'https://github.com/desktop-app/tmarkdown.git', 'dd7cf4866be733acc1e22becc257143f4720c198'),
    ]
    env = os.environ.copy()
    env['GIT_LFS_SKIP_SMUDGE'] = '1'
    for name, url, rev in pins:
        dest = ctx.libs_dir / name
        if dest.exists():
            shutil.rmtree(dest)
        dest.mkdir(parents=True)
        run(['git', 'init'], cwd=dest, env=env)
        run(['git', 'remote', 'add', 'origin', url], cwd=dest, env=env)
        res = subprocess.run(['git', 'fetch', '--depth=1', 'origin', rev], cwd=dest, env=env)
        if res.returncode != 0:
            run(['git', 'fetch', '--depth=1', 'origin', 'HEAD'], cwd=dest, env=env)
        run(['git', 'checkout', 'FETCH_HEAD'], cwd=dest, env=env)
        if name == 'wallet-engine':
            run(['git', 'apply', str(ctx.patches_dir / 'wallet-engine.patch')], cwd=dest, env=env)
            cargo_toml = dest / 'Cargo.toml'
            if cargo_toml.exists():
                cargo_toml.write_text(
                    cargo_toml.read_text(encoding='utf-8').replace('"=1.0.229"', '"1.0"'),
                    encoding='utf-8',
                )

    cargo_env = os.environ.copy()
    cargo_env['CARGO_HOME'] = str(CACHE_DIR / 'cargo')
    cargo_env['XWIN_CACHE_DIR'] = str(XWIN_DIR)
    cargo_env['CARGO_BUILD_JOBS'] = str(CARGO_JOBS)
    (CACHE_DIR / 'cargo').mkdir(parents=True, exist_ok=True)

    crate = ctx.libs_dir / 'tdesktop_rust'
    if crate.exists():
        shutil.rmtree(crate)
    run(['cargo', 'new', '--lib', '--vcs', 'none', str(crate)], env=cargo_env)
    (crate / 'src' / 'lib.rs').write_text(
        'pub use ::tlottie;\n'
        'pub use ::wallet_engine;\n'
        'pub use ::tinyasr;\n'
        'pub use ::tinylid;\n'
        'pub use ::tmath_c;\n'
        'pub use ::tmarkdown_c;\n',
        encoding='utf-8',
    )
    run(['cargo', 'add', '--path', '../tlottie', '--features', 'c-api'], cwd=crate, env=cargo_env)
    run(['cargo', 'add', '--path', '../wallet-engine'], cwd=crate, env=cargo_env)
    run(['cargo', 'add', '--path', '../tinyasr', '--features', 'c-api'], cwd=crate, env=cargo_env)
    run(['cargo', 'add', '--path', '../tinylid', '--features', 'c-api'], cwd=crate, env=cargo_env)
    run(['cargo', 'add', '--path', '../tmath/ffi'], cwd=crate, env=cargo_env)
    run(['cargo', 'add', '--path', '../tmarkdown/ffi'], cwd=crate, env=cargo_env)

    run([
        'cargo', 'xwin', 'rustc', '--lib', '--release',
        '--crate-type', 'staticlib', '--crate-type', 'cdylib',
        '--target', ctx.rust_target,
        '--config', "profile.release.opt-level='z'",
        '--config', "profile.release.lto='thin'",
        '--config', 'profile.release.codegen-units=1',
        '--config', "profile.release.panic='unwind'",
        '--config', 'profile.release.package.tlottie.opt-level=3',
        '--config', 'profile.release.package.tinyasr.opt-level=3',
        '--config', 'profile.release.package.tinylid.opt-level=3',
        '--config', 'profile.release.package.tmath.opt-level=3',
        '--config', 'profile.release.package.tmarkdown.opt-level=3',
        '--config', f"target.{ctx.rust_target}.rustflags=['-C','target-feature=+crt-static']",
        '--', '--print', 'native-static-libs',
    ], cwd=crate, env=cargo_env)

    out = crate / 'out'
    for sub in ['lib', 'include/tlottie', 'include/wallet_engine', 'include/tinyasr', 'include/tinylid', 'include/tmath', 'include/tmarkdown', 'src/wallet_engine']:
        (out / sub).mkdir(parents=True, exist_ok=True)
    shutil.copy2(crate / 'target' / ctx.rust_target / 'release' / 'tdesktop_rust.lib', out / 'lib' / 'tdesktop_rust.lib')
    shutil.copy2(ctx.libs_dir / 'tlottie/include/tlottie.h', out / 'include/tlottie/tlottie.h')
    shutil.copy2(ctx.libs_dir / 'tinyasr/include/tinyasr.h', out / 'include/tinyasr/tinyasr.h')
    shutil.copy2(ctx.libs_dir / 'tinylid/include/tinylid.h', out / 'include/tinylid/tinylid.h')
    shutil.copy2(ctx.libs_dir / 'tmath/include/tmath.h', out / 'include/tmath/tmath.h')
    shutil.copytree(ctx.libs_dir / 'tmath/replay', out / 'include/tmath', dirs_exist_ok=True)
    shutil.copy2(ctx.libs_dir / 'tmarkdown/include/tmarkdown.h', out / 'include/tmarkdown/tmarkdown.h')
    run([
        'cargo', 'run', '--manifest-path', '../wallet-engine/bindgen/cpp/bindgen/Cargo.toml',
        '--locked', '--',
        '--library', '--out-dir', str(out / 'include/wallet_engine'),
        str(crate / 'target' / ctx.rust_target / 'release' / 'tdesktop_rust.dll'),
    ], cwd=crate, env=cargo_env)
    shutil.move(
        str(out / 'include/wallet_engine/wallet_engine.cpp'),
        str(out / 'src/wallet_engine/wallet_engine.cpp'),
    )


STAGES = [
    ('patches', stage_patches),
    ('regex', stage_regex),
    ('nv-codec-headers', stage_nv_codec_headers),
    ('zlib', stage_zlib),
    ('mozjpeg', stage_mozjpeg),
    ('openssl3', stage_openssl3),
    ('opus', stage_opus),
    ('rnnoise', stage_rnnoise),
    ('dav1d', stage_dav1d),
    ('openh264', stage_openh264),
    ('libavif', stage_libavif),
    ('libwebp', stage_libwebp),
    ('libjxl', stage_libjxl),
    ('liblcms2', stage_liblcms2),
    ('libvpx', stage_libvpx),
    ('ffmpeg', stage_ffmpeg),
    ('libheif', stage_libheif),
    ('openal-soft', stage_openal),
    ('qt6_windows7', stage_qt6_windows7),
    ('tg_angle', stage_tg_angle),
    ('qt', stage_qt),
    ('tg_owt', stage_tg_owt),
    ('tde2e', stage_tde2e),
    ('tdesktop_rust', stage_tdesktop_rust),
]


def stage_signature(name: str, fn) -> str:
    payload = inspect.getsource(fn)
    if name == 'qt':
        payload += f'\nQT_VERSION={QT_VERSION}\n'
    return hashlib.sha256(payload.encode('utf-8')).hexdigest()[:16]


def prune_libs(ctx: CrossCtx):
    removable = [
        ctx.libs_dir / f'qt_{QT_VERSION}',
        ctx.libs_dir / 'tdesktop_rust' / 'target',
        ctx.libs_dir / 'wallet-engine',
        ctx.libs_dir / 'tinyasr',
        ctx.libs_dir / 'tlottie',
        ctx.libs_dir / 'tinylid',
        ctx.libs_dir / 'tmath',
        ctx.libs_dir / 'tmarkdown',
        ctx.libs_dir / 'tde2e' / 'out' / 'host',
        ctx.libs_dir / 'libjxl' / 'build-rel',
        ctx.libs_dir / 'libheif' / 'build-rel',
        ctx.libs_dir / 'libavif' / 'build-rel',
        ctx.libs_dir / 'libwebp' / 'build-rel',
        ctx.libs_dir / 'libvpx' / 'build-rel',
        ctx.libs_dir / 'zlib' / 'build-rel',
        ctx.libs_dir / 'mozjpeg' / 'build-rel',
        ctx.libs_dir / 'openal-soft' / 'build' / 'CMakeFiles',
        ctx.libs_dir / 'tg_owt' / 'out' / 'Release' / 'CMakeFiles',
        ctx.libs_dir / 'tg_angle' / 'out' / 'CMakeFiles',
    ]
    for path in removable:
        if path.exists():
            print(f'[win_cross:{ctx.arch}] Prune {path}', flush=True)
            shutil.rmtree(path, ignore_errors=True)
    qt_install = ctx.libs_dir / f'Qt-{QT_VERSION}'
    for obj in ctx.libs_dir.rglob('*.obj'):
        if qt_install in obj.parents or ctx.local_dir in obj.parents:
            continue
        obj.unlink(missing_ok=True)
    for git_dir in list(ctx.libs_dir.rglob('.git')):
        if git_dir.is_dir():
            shutil.rmtree(git_dir, ignore_errors=True)
        elif git_dir.is_file():
            git_dir.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--arch', required=True, choices=['x64', 'arm64'])
    parser.add_argument('--only', default='', help='Comma-separated list of stage names to run')
    parser.add_argument('--force', action='store_true', help='Re-run even if stage stamp exists')
    parser.add_argument('--prune', action='store_true', help='Remove intermediate build files after staging')
    args = parser.parse_args()

    ctx = CrossCtx(args.arch)
    os.environ['WIN_CROSS_ARCH'] = ctx.arch
    only_set = set(s.strip() for s in args.only.split(',') if s.strip())
    is_ci = os.environ.get('CI', '').lower() == 'true'

    for name, fn in STAGES:
        if only_set and name not in only_set:
            continue
        stamp = ctx.stamps_dir / f'{name}.done'
        sig = stage_signature(name, fn)
        cached = False
        if stamp.exists() and not args.force:
            saved = stamp.read_text(encoding='utf-8').strip()
            cached = (saved == sig) or (not is_ci and saved == 'ok')
        if cached:
            print(f'[win_cross:{ctx.arch}] SKIP {name} (cached)', flush=True)
            continue
        print(f'================ [win_cross:{ctx.arch}] STAGE: {name} ================', flush=True)
        fn(ctx)
        stamp.write_text(sig + '\n', encoding='utf-8')
        print(f'================ [win_cross:{ctx.arch}] DONE:  {name} ================', flush=True)

    if args.prune:
        prune_libs(ctx)


if __name__ == '__main__':
    sys.exit(main())
