#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../../.." && pwd)"

APP_ID="com.ayugram.desktop"
ARCH="$(uname -m)"
LINUX_TARGET="linux-x64"
[ "$ARCH" = "aarch64" ] && LINUX_TARGET="linux-arm64"
BINARY_PATH=""
OUT_DIR="${REPO_ROOT}/out/flatpak"
BUILD_BINARY=0
INSTALL_USER=0
DOCKER_IMAGE="${CENTOS_ENV_IMAGE:-ghcr.io/telegramdesktop/tdesktop/centos_env@sha256:272d0ec58812bdb2c5ae92e564bf9b50b450d5096840b5abdfd21d469b13f5ae}"
API_ID="${TDESKTOP_API_ID:-2040}"
API_HASH="${TDESKTOP_API_HASH:-b18441a1ff607e10a989891a5462e627}"
CCACHE_DIR_HOST="${FLATPAK_CCACHE_DIR:-}"
ENABLE_LTO=1

usage() {
	cat <<EOF
Usage: $(basename "$0") [options]

Options:
  --build-binary          Build out/Release/AyuGram via centos_env Docker before packaging
  --binary PATH           Use an existing AyuGram binary (default: out/Release/AyuGram)
  --out-dir DIR           Output directory for .flatpak bundle (default: out/flatpak)
  --docker-image IMAGE    centos_env image for --build-binary (default: ${DOCKER_IMAGE})
  --ccache-dir DIR        Host ccache directory mounted into centos_env
  --no-lto                Pass -DDESKTOP_APP_ENABLE_LTO=OFF when building binary
  --api-id ID             Telegram API ID (default: env TDESKTOP_API_ID or 2040)
  --api-hash HASH         Telegram API hash (default: env TDESKTOP_API_HASH)
  --install               Install built Flatpak directly into --user instead of only bundling
  -h, --help              Show this help
EOF
}

while [ $# -gt 0 ]; do
	case "$1" in
		--build-binary)
			BUILD_BINARY=1
			shift
			;;
		--binary)
			BINARY_PATH="$2"
			shift 2
			;;
		--out-dir)
			OUT_DIR="$2"
			shift 2
			;;
		--docker-image)
			DOCKER_IMAGE="$2"
			shift 2
			;;
		--ccache-dir)
			CCACHE_DIR_HOST="$2"
			shift 2
			;;
		--no-lto)
			ENABLE_LTO=0
			shift
			;;
		--api-id)
			API_ID="$2"
			shift 2
			;;
		--api-hash)
			API_HASH="$2"
			shift 2
			;;
		--install)
			INSTALL_USER=1
			shift
			;;
		-h|--help)
			usage
			exit 0
			;;
		*)
			echo "Unknown option: $1" >&2
			usage >&2
			exit 64
			;;
	esac
done

if [ "$BUILD_BINARY" -eq 1 ]; then
	DOCKER_ARGS=(
		--rm
		-u "$(id -u):$(id -g)"
		-e "CI=${CI:-}"
		-e "CMAKE_BUILD_PARALLEL_LEVEL=${FLATPAK_BUILD_JOBS:-6}"
		-v "${REPO_ROOT}:/usr/src/tdesktop"
	)
	CMAKE_EXTRA_ARGS=(
		-D "TDESKTOP_API_ID=${API_ID}"
		-D "TDESKTOP_API_HASH=${API_HASH}"
	)
	if [ "$ENABLE_LTO" -eq 0 ]; then
		CMAKE_EXTRA_ARGS+=(-D "DESKTOP_APP_ENABLE_LTO=OFF")
	fi
	if [ -n "$CCACHE_DIR_HOST" ]; then
		mkdir -p "$CCACHE_DIR_HOST"
		DOCKER_ARGS+=(
			-v "${CCACHE_DIR_HOST}:/ccache"
			-e CCACHE_DIR=/ccache
			-e CCACHE_BASEDIR=/usr/src/tdesktop
			-e CCACHE_COMPRESS=1
			-e CCACHE_NOHASHDIR=1
			-e CCACHE_PCH_EXTSUM=1
			-e CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-1.5G}"
			-e CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime
		)
	fi
	if [ -f "${REPO_ROOT}/cmake/external/boost/CMakeLists.txt" ] && grep -q 'find_package(Boost COMPONENTS regex REQUIRED)' "${REPO_ROOT}/cmake/external/boost/CMakeLists.txt"; then
		python3 - "${REPO_ROOT}/cmake/external/boost/CMakeLists.txt" <<'PY'
import sys
from pathlib import Path
p = Path(sys.argv[1])
s = p.read_text()
old = """    find_package(Boost COMPONENTS regex REQUIRED)
    target_link_libraries(external_boost_regex INTERFACE Boost::regex)"""
new = """    find_package(Boost COMPONENTS regex QUIET)
    if (TARGET Boost::regex)
        target_link_libraries(external_boost_regex INTERFACE Boost::regex)
    else()
        find_package(Boost REQUIRED)
        if (TARGET Boost::headers)
            target_link_libraries(external_boost_regex INTERFACE Boost::headers)
        else()
            target_link_libraries(external_boost_regex INTERFACE Boost::boost)
        endif()
    endif()"""
if old in s:
    p.write_text(s.replace(old, new, 1))
PY
	fi
	echo "[flatpak] Building AyuGram binary (${LINUX_TARGET}, Qt 6) via ${DOCKER_IMAGE}..."
	if [ -n "$CCACHE_DIR_HOST" ]; then
		docker run "${DOCKER_ARGS[@]}" "${DOCKER_IMAGE}" \
			bash -ec 'unset CCACHE_DISABLE; ccache -z || true; /usr/src/tdesktop/Telegram/build/docker/centos_env/build.sh "$@"; ccache -c || true; ccache -s || true' _ \
			--target "${LINUX_TARGET}" --qt 6 \
			"${CMAKE_EXTRA_ARGS[@]}"
	else
		docker run "${DOCKER_ARGS[@]}" "${DOCKER_IMAGE}" \
			/usr/src/tdesktop/Telegram/build/docker/centos_env/build.sh \
			--target "${LINUX_TARGET}" --qt 6 \
			"${CMAKE_EXTRA_ARGS[@]}"
	fi
fi

if [ -z "$BINARY_PATH" ]; then
	for cand in \
		"${REPO_ROOT}/out/${LINUX_TARGET}-native-qt6/AyuGram" \
		"${REPO_ROOT}/out/${LINUX_TARGET}-native-qt6/Release/AyuGram" \
		"${REPO_ROOT}/out/Release/AyuGram"; do
		if [ -x "$cand" ]; then
			BINARY_PATH="$cand"
			break
		fi
	done
fi

if [ -z "$BINARY_PATH" ] || [ ! -x "$BINARY_PATH" ]; then
	echo "AyuGram binary not found or not executable: ${BINARY_PATH:-<auto>}" >&2
	echo "Pass --build-binary or --binary /path/to/AyuGram." >&2
	exit 1
fi

if ! command -v flatpak >/dev/null 2>&1; then
	echo "Missing required tool: flatpak" >&2
	exit 1
fi

mkdir -p "$OUT_DIR"
STAGE_DIR="${OUT_DIR}/.stage-$$"
mkdir -p "$STAGE_DIR"
cleanup() {
	rm -rf "$STAGE_DIR"
}
trap cleanup EXIT

if command -v flatpak-builder >/dev/null 2>&1; then
	FLATPAK_BUILDER_CMD=(flatpak-builder)
elif flatpak info org.flatpak.Builder >/dev/null 2>&1; then
	FLATPAK_BUILDER_CMD=(flatpak run --filesystem="${STAGE_DIR}" org.flatpak.Builder)
else
	echo "Missing flatpak-builder (install flatpak-builder or 'flatpak install --user flathub org.flatpak.Builder')" >&2
	exit 1
fi

echo "[flatpak] Staging binary and XDG resources..."
cp -L "$BINARY_PATH" "${STAGE_DIR}/AyuGram"
chmod 755 "${STAGE_DIR}/AyuGram"
cp "${SCRIPT_DIR}/${APP_ID}.yml" "${STAGE_DIR}/${APP_ID}.yml"

install -Dm644 "${REPO_ROOT}/lib/xdg/${APP_ID}.desktop" \
	"${STAGE_DIR}/usr/share/applications/${APP_ID}.desktop"
install -Dm644 "${REPO_ROOT}/lib/xdg/${APP_ID}.service" \
	"${STAGE_DIR}/usr/share/dbus-1/services/${APP_ID}.service"
install -Dm644 "${REPO_ROOT}/lib/xdg/${APP_ID}.metainfo.xml" \
	"${STAGE_DIR}/usr/share/metainfo/${APP_ID}.metainfo.xml"

for size in 16 32 48 64 128 256 512; do
	install -Dm644 "${REPO_ROOT}/Telegram/Resources/art/icon${size}.png" \
		"${STAGE_DIR}/usr/share/icons/hicolor/${size}x${size}/apps/${APP_ID}.png"
done

install -Dm644 "${REPO_ROOT}/Telegram/Resources/icons/tray_monochrome.svg" \
	"${STAGE_DIR}/usr/share/icons/hicolor/symbolic/apps/${APP_ID}-symbolic.svg"
install -Dm644 "${REPO_ROOT}/Telegram/Resources/icons/tray_monochrome_attention.svg" \
	"${STAGE_DIR}/usr/share/icons/hicolor/symbolic/apps/${APP_ID}-attention-symbolic.svg"
install -Dm644 "${REPO_ROOT}/Telegram/Resources/icons/tray_monochrome_mute.svg" \
	"${STAGE_DIR}/usr/share/icons/hicolor/symbolic/apps/${APP_ID}-mute-symbolic.svg"

BUNDLE_PATH="${OUT_DIR}/AyuGram-${ARCH}.flatpak"
echo "[flatpak] Running flatpak-builder..."
(
	cd "$STAGE_DIR"
	EXTRA_FB_ARGS=(--repo=repo --force-clean --disable-rofiles-fuse)
	if flatpak info --user "org.gnome.Sdk//50" >/dev/null 2>&1; then
		EXTRA_FB_ARGS+=(--user)
	fi
	if [ "$INSTALL_USER" -eq 1 ]; then
		EXTRA_FB_ARGS+=(--user --install)
	fi
	"${FLATPAK_BUILDER_CMD[@]}" "${EXTRA_FB_ARGS[@]}" build-dir "${APP_ID}.yml"
	flatpak build-bundle repo "$BUNDLE_PATH" "$APP_ID"
)

echo "[flatpak] Done: ${BUNDLE_PATH}"
