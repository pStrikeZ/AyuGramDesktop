#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../../.." && pwd)"

APP_ID="com.ayugram.desktop"
OUT_DIR=""
REPO_SLUG=""
PAGES_BASE=""
EXTRA_URL=""
EXTRA_SHA256=""
EXTRA_SIZE=""
EXTRA_INSTALLED_SIZE="0"
VERSION_LABEL=""

usage() {
	cat <<EOF
Usage: $(basename "$0") \\
  --output-dir DIR \\
  --repo-slug OWNER/REPO \\
  --extra-url URL \\
  --extra-sha256 SHA256 \\
  --extra-size BYTES \\
  [--extra-installed-size BYTES] \\
  [--pages-base URL] \\
  [--version LABEL]
EOF
}

while [ $# -gt 0 ]; do
	case "$1" in
		--output-dir)
			OUT_DIR="$2"
			shift 2
			;;
		--repo-slug)
			REPO_SLUG="$2"
			shift 2
			;;
		--pages-base)
			PAGES_BASE="$2"
			shift 2
			;;
		--extra-url)
			EXTRA_URL="$2"
			shift 2
			;;
		--extra-sha256)
			EXTRA_SHA256="$2"
			shift 2
			;;
		--extra-size)
			EXTRA_SIZE="$2"
			shift 2
			;;
		--extra-installed-size)
			EXTRA_INSTALLED_SIZE="$2"
			shift 2
			;;
		--version)
			VERSION_LABEL="$2"
			shift 2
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

if [ -z "$OUT_DIR" ] || [ -z "$REPO_SLUG" ] || [ -z "$EXTRA_URL" ] || [ -z "$EXTRA_SHA256" ] || [ -z "$EXTRA_SIZE" ]; then
	echo "Missing required arguments" >&2
	usage >&2
	exit 64
fi

EXTRA_SHA256="${EXTRA_SHA256#sha256:}"
if ! echo "$EXTRA_SHA256" | grep -Eq '^[0-9a-fA-F]{64}$'; then
	echo "Invalid --extra-sha256: ${EXTRA_SHA256}" >&2
	exit 1
fi

if [ -z "$PAGES_BASE" ]; then
	OWNER="$(echo "${REPO_SLUG}" | cut -d/ -f1 | tr '[:upper:]' '[:lower:]')"
	REPO_NAME="$(echo "${REPO_SLUG}" | cut -d/ -f2)"
	PAGES_BASE="https://${OWNER}.github.io/${REPO_NAME}"
fi
PAGES_BASE="${PAGES_BASE%/}"

WORK_TMP="$(mktemp -d)"
GNUPG_TMP=""
cleanup() {
	rm -rf "${WORK_TMP}"
	if [ -n "$GNUPG_TMP" ] && [ -d "$GNUPG_TMP" ]; then
		rm -rf "$GNUPG_TMP"
	fi
}
trap cleanup EXIT

BUILD_DIR="${WORK_TMP}/build"
mkdir -p "${BUILD_DIR}/files/bin"

cat > "${BUILD_DIR}/metadata" <<EOF
[Application]
name=${APP_ID}
runtime=org.gnome.Platform/x86_64/50
sdk=org.gnome.Sdk/x86_64/50
EOF

cat > "${BUILD_DIR}/files/bin/ayugram-desktop" <<'EOF'
#!/bin/sh
exec /app/extra/AyuGram "$@"
EOF
chmod 755 "${BUILD_DIR}/files/bin/ayugram-desktop"

cat > "${BUILD_DIR}/files/bin/apply_extra" <<'EOF'
#!/bin/sh
set -e
tar --no-same-owner -xJf AyuGram.tar.xz
chmod 755 AyuGram
rm -f AyuGram.tar.xz
EOF
chmod 755 "${BUILD_DIR}/files/bin/apply_extra"

install -Dm644 "${REPO_ROOT}/lib/xdg/${APP_ID}.desktop" \
	"${BUILD_DIR}/files/share/applications/${APP_ID}.desktop"
sed -i 's|^TryExec=.*|TryExec=ayugram-desktop|' \
	"${BUILD_DIR}/files/share/applications/${APP_ID}.desktop"
sed -i 's|^Exec=env DESKTOPINTEGRATION=1 AyuGram .*|Exec=ayugram-desktop -- %u|' \
	"${BUILD_DIR}/files/share/applications/${APP_ID}.desktop"
sed -i 's|^Exec=AyuGram -quit|Exec=ayugram-desktop -quit|' \
	"${BUILD_DIR}/files/share/applications/${APP_ID}.desktop"

install -Dm644 "${REPO_ROOT}/lib/xdg/${APP_ID}.service" \
	"${BUILD_DIR}/files/share/dbus-1/services/${APP_ID}.service"
sed -i 's|^Exec=.*|Exec=/app/bin/ayugram-desktop|' \
	"${BUILD_DIR}/files/share/dbus-1/services/${APP_ID}.service"

install -Dm644 "${REPO_ROOT}/lib/xdg/${APP_ID}.metainfo.xml" \
	"${BUILD_DIR}/files/share/metainfo/${APP_ID}.metainfo.xml"

for size in 16 32 48 64 128 256 512; do
	install -Dm644 "${REPO_ROOT}/Telegram/Resources/art/icon${size}.png" \
		"${BUILD_DIR}/files/share/icons/hicolor/${size}x${size}/apps/${APP_ID}.png"
done

install -Dm644 "${REPO_ROOT}/Telegram/Resources/icons/tray_monochrome.svg" \
	"${BUILD_DIR}/files/share/icons/hicolor/symbolic/apps/${APP_ID}-symbolic.svg"
install -Dm644 "${REPO_ROOT}/Telegram/Resources/icons/tray_monochrome_attention.svg" \
	"${BUILD_DIR}/files/share/icons/hicolor/symbolic/apps/${APP_ID}-attention-symbolic.svg"
install -Dm644 "${REPO_ROOT}/Telegram/Resources/icons/tray_monochrome_mute.svg" \
	"${BUILD_DIR}/files/share/icons/hicolor/symbolic/apps/${APP_ID}-mute-symbolic.svg"

flatpak build-finish "${BUILD_DIR}" \
	--command=ayugram-desktop \
	--share=ipc \
	--socket=fallback-x11 \
	--socket=wayland \
	--socket=pulseaudio \
	--device=all \
	--share=network \
	--filesystem=xdg-download \
	--talk-name=org.kde.StatusNotifierWatcher \
	--talk-name=org.gnome.Mutter.IdleMonitor \
	--talk-name=com.canonical.AppMenu.Registrar \
	--talk-name=com.canonical.indicator.application \
	--talk-name=org.freedesktop.Notifications \
	--talk-name=org.freedesktop.portal.Desktop \
	--talk-name=org.freedesktop.portal.OpenURI \
	--talk-name=org.freedesktop.portal.FileChooser \
	--talk-name=org.sigxcpu.Feedback \
	--extra-data="AyuGram.tar.xz:${EXTRA_SHA256}:${EXTRA_SIZE}:${EXTRA_INSTALLED_SIZE}:${EXTRA_URL}"

rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}/flatpak"
REPO_DIR="${OUT_DIR}/flatpak/repo"
ostree init --mode=archive-z2 --repo="${REPO_DIR}"

GPG_ARGS=()
GPG_PUB_B64=""
if [ -n "${FLATPAK_GPG_PRIVATE_KEY:-}" ] && [ -n "${FLATPAK_GPG_KEY_ID:-}" ]; then
	GNUPG_TMP="$(mktemp -d)"
	chmod 700 "${GNUPG_TMP}"
	export GNUPGHOME="${GNUPG_TMP}"
	printf '%s' "${FLATPAK_GPG_PRIVATE_KEY}" | base64 -d | gpg --batch --import
	GPG_ARGS=(--gpg-sign="${FLATPAK_GPG_KEY_ID}" --gpg-homedir="${GNUPG_TMP}")
	GPG_PUB_B64="$(gpg --export "${FLATPAK_GPG_KEY_ID}" | base64 -w 0)"
fi

SUBJECT="Export ${APP_ID}"
if [ -n "${VERSION_LABEL}" ]; then
	SUBJECT="Export ${APP_ID} (${VERSION_LABEL})"
fi

flatpak build-export \
	--arch=x86_64 \
	--no-update-summary \
	--disable-sandbox \
	--subject="${SUBJECT}" \
	"${GPG_ARGS[@]}" \
	"${REPO_DIR}" "${BUILD_DIR}" master

flatpak build-update-repo --generate-static-deltas "${GPG_ARGS[@]}" "${REPO_DIR}"

touch "${OUT_DIR}/.nojekyll"
{
	echo "[Flatpak Repo]"
	echo "Title=AyuGram Desktop (Mod)"
	echo "Url=${PAGES_BASE}/flatpak/repo/"
	echo "Homepage=https://github.com/${REPO_SLUG}"
	echo "Comment=AyuGram Desktop custom builds"
	if [ -n "${GPG_PUB_B64}" ]; then
		echo "GPGKey=${GPG_PUB_B64}"
	fi
} > "${OUT_DIR}/flatpak/ayugram.flatpakrepo"

REMOTE_FLAGS="--user --if-not-exists"
if [ -z "${GPG_PUB_B64}" ]; then
	REMOTE_FLAGS="${REMOTE_FLAGS} --no-gpg-verify"
fi

DISPLAY_VER="${VERSION_LABEL:-$(basename "${EXTRA_URL}")}"
printf '%s\n' \
	'<!doctype html>' \
	'<html lang="en">' \
	'<head>' \
	'  <meta charset="utf-8">' \
	'  <title>AyuGram Desktop Flatpak Repository</title>' \
	'</head>' \
	'<body>' \
	'  <h1>AyuGram Desktop Flatpak Repository</h1>' \
	"  <p>Latest release: ${DISPLAY_VER}</p>" \
	"  <p>Extra-data archive: <a href=\"${EXTRA_URL}\">$(basename "${EXTRA_URL}")</a></p>" \
	"  <pre>flatpak remote-add ${REMOTE_FLAGS} ayugram-mod ${PAGES_BASE}/flatpak/ayugram.flatpakrepo" \
	"flatpak install --user ayugram-mod ${APP_ID}" \
	"flatpak update --user ${APP_ID}</pre>" \
	'</body>' \
	'</html>' > "${OUT_DIR}/index.html"

chmod -R a+rX "${OUT_DIR}"

echo "Built extra-data Flatpak Pages repository at ${OUT_DIR}:"
du -sh "${OUT_DIR}"
ostree refs --repo="${REPO_DIR}"
