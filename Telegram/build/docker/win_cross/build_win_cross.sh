#!/usr/bin/env bash
set -euo pipefail

ARCH=""
API_ID="${TDESKTOP_API_ID:-2040}"
API_HASH="${TDESKTOP_API_HASH:-b18441a1ff607e10a989891a5462e627}"
QT_VERSION="${QT_VERSION:-6.12.0}"
JOBS="${WIN_CROSS_JOBS_HEAVY:-7}"
ENABLE_LTO=0

while [ $# -gt 0 ]; do
    case "$1" in
        --arch)
            ARCH="$2"
            shift 2
            ;;
        --api-id)
            API_ID="$2"
            shift 2
            ;;
        --api-hash)
            API_HASH="$2"
            shift 2
            ;;
        --jobs)
            JOBS="$2"
            shift 2
            ;;
        --lto)
            ENABLE_LTO=1
            shift
            ;;
        --no-lto)
            ENABLE_LTO=0
            shift
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 1
            ;;
    esac
done

if [ "$ARCH" != "x64" ] && [ "$ARCH" != "arm64" ]; then
    echo "Usage: $0 --arch <x64|arm64> [--api-id ID] [--api-hash HASH] [--jobs N] [--lto|--no-lto]" >&2
    exit 1
fi

SPECIAL_TARGET="win64"
[ "$ARCH" = "arm64" ] && SPECIAL_TARGET="winarm"

export QT="${QT_VERSION}"
OUT_DIR="/work/tdesktop/out/windows-${ARCH}-linux-cross"
LIBS_DIR="/cache/libs/${ARCH}"
HOST_QT="/cache/host/Qt-${QT_VERSION}-host"
HOST_CODEGEN="/cache/host/host_codegen"
TOOLCHAIN="/work/tdesktop/Telegram/build/docker/win_cross/toolchain-win-clang-cl.cmake"
PATCHES_DIR="/work/tdesktop/Telegram/build/docker/win_cross/patches"

apply_patch_if_needed() {
    local repo="$1"
    local patch="$2"
    if [ -f "$patch" ] && [ -d "$repo" ]; then
        if ! git -C "$repo" apply --reverse --check "$patch" >/dev/null 2>&1; then
            git -C "$repo" apply "$patch"
        fi
    fi
}

apply_patch_if_needed /work/tdesktop/Telegram/lib_webview "${PATCHES_DIR}/lib_webview_clang_cl.patch"
apply_patch_if_needed /work/tdesktop/Telegram/lib_ui "${PATCHES_DIR}/lib_ui_clang_cl.patch"

EXTRA_CXX_FLAGS="/FI/work/tdesktop/Telegram/build/docker/win_cross/clang_cl_compat.h -Xclang -fno-pch-timestamp -Wno-c++11-narrowing -Wno-clang-cl-pch -Wno-deprecated-this-capture -Wno-missing-field-initializers -Wno-missing-designated-field-initializers"
EXTRA_C_FLAGS=""
LTO_CMAKE_FLAG="OFF"
if [ "$ENABLE_LTO" -eq 1 ]; then
    EXTRA_CXX_FLAGS="${EXTRA_CXX_FLAGS} -flto=thin"
    EXTRA_C_FLAGS="-flto=thin"
    LTO_CMAKE_FLAG="ON"
fi

CCACHE_CMAKE_ARGS=()
if [ -n "${CCACHE_DIR:-}" ] && command -v ccache >/dev/null 2>&1; then
    export CCACHE_BASEDIR=/work/tdesktop
    export CCACHE_COMPRESS=1
    export CCACHE_COMPRESSLEVEL=6
    export CCACHE_NOHASHDIR=true
    export CCACHE_PCH_EXTSUM=true
    export CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime,file_macro
    CCACHE_CMAKE_ARGS+=(
        -DCMAKE_C_COMPILER_LAUNCHER=ccache
        -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
    )
    ccache -z || true
fi

echo "[build_win_cross] Configuring Windows ${ARCH} (${SPECIAL_TARGET}, LTO=${LTO_CMAKE_FLAG}) -> ${OUT_DIR}"
cmake -S /work/tdesktop -B "${OUT_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN}" \
    -DWIN_CROSS_ARCH="${ARCH}" \
    -DXWIN_DIR="${XWIN_DIR:-/cache/xwin}" \
    -DDESKTOP_APP_SPECIAL_TARGET="" \
    -DDESKTOP_APP_USE_PACKAGED=OFF \
    -DDESKTOP_APP_LIBS_LOC="${LIBS_DIR}" \
    -DDESKTOP_APP_BUILD_TARGET="windows-${ARCH}" \
    -DDESKTOP_APP_BUILD_MODE="cross" \
    -DDESKTOP_APP_QT_MAJOR="6" \
    -DDESKTOP_APP_HOST_QT_PATH="${HOST_QT}" \
    -DDESKTOP_APP_HOST_CODEGEN_DIR="${HOST_CODEGEN}" \
    -DDESKTOP_APP_DISABLE_CRASH_REPORTS=ON \
    -DDESKTOP_APP_DISABLE_AUTOUPDATE=ON \
    -DDESKTOP_APP_ENABLE_LTO="${LTO_CMAKE_FLAG}" \
    -DWIN_CROSS_EXTRA_C_FLAGS="${EXTRA_C_FLAGS}" \
    -DWIN_CROSS_EXTRA_CXX_FLAGS="${EXTRA_CXX_FLAGS}" \
    -DTDESKTOP_API_ID="${API_ID}" \
    -DTDESKTOP_API_HASH="${API_HASH}" \
    -DCMAKE_JOB_POOLS="compile=${JOBS};link=1" \
    -DCMAKE_JOB_POOL_COMPILE=compile \
    -DCMAKE_JOB_POOL_LINK=link \
    "${CCACHE_CMAKE_ARGS[@]}"

echo "[build_win_cross] Building Telegram (${ARCH}) with -j${JOBS}..."
cmake --build "${OUT_DIR}" --target Telegram --parallel "${JOBS}"

if [ -n "${CCACHE_DIR:-}" ] && command -v ccache >/dev/null 2>&1; then
    ccache -c || true
    ccache -s || true
fi

echo "[build_win_cross] Done! Verifying PE headers:"
llvm-readobj --file-headers "${OUT_DIR}/AyuGram.exe" 2>/dev/null || \
    llvm-readobj --file-headers "${OUT_DIR}/Telegram.exe" 2>/dev/null || true
