#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../../../.." && pwd)"
IMAGE_NAME="${WIN_CROSS_IMAGE:-ayugram-win-cross:latest}"
CACHE_DIR="${WIN_CROSS_CACHE_DIR:-${REPO_ROOT}/out/win-cross-cache}"

mkdir -p "${CACHE_DIR}/libs"

if [ "${1:-}" = "--build-image" ]; then
    shift
    docker build -t "${IMAGE_NAME}" "${SCRIPT_DIR}"
    if [ $# -eq 0 ]; then
        exit 0
    fi
fi

if ! docker image inspect "${IMAGE_NAME}" >/dev/null 2>&1; then
    echo "[win_cross] Building Docker image ${IMAGE_NAME}..."
    docker build -t "${IMAGE_NAME}" "${SCRIPT_DIR}"
fi

EXTRA_DOCKER_ARGS=()
if [ -n "${WIN_CROSS_CCACHE_DIR:-}" ]; then
    mkdir -p "${WIN_CROSS_CCACHE_DIR}"
    EXTRA_DOCKER_ARGS+=(
        -v "${WIN_CROSS_CCACHE_DIR}:/ccache"
        -e CCACHE_DIR=/ccache
        -e CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-1.5G}"
    )
fi

exec docker run --rm \
    -u "$(id -u):$(id -g)" \
    -e HOME=/tmp \
    -e LC_ALL=C.UTF-8 \
    -e CI="${CI:-}" \
    -e QT_VERSION="${QT_VERSION:-6.12.0}" \
    -e CARGO_HOME=/cache/cargo \
    -e XWIN_DIR=/cache/xwin \
    -e NUGET_CACHE_DIR=/cache/nuget \
    -v "${REPO_ROOT}:/work/tdesktop" \
    -v "${CACHE_DIR}:/cache" \
    -v "${CACHE_DIR}/libs:/work/Libraries" \
    "${EXTRA_DOCKER_ARGS[@]}" \
    -w /work/tdesktop \
    "${IMAGE_NAME}" \
    "$@"
