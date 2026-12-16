#!/usr/bin/env bash
set -euo pipefail

XWIN_DIR="${XWIN_DIR:-/cache/xwin}"
STAMP="${XWIN_DIR}/.xwin_ready_v1"

if [ -f "$STAMP" ]; then
    echo "[init_xwin] Using cached xwin SDK at ${XWIN_DIR}"
    exit 0
fi

mkdir -p "${XWIN_DIR}"
echo "[init_xwin] Downloading and splatting MSVC CRT + Windows SDK (x86_64, aarch64)..."
xwin \
    --accept-license \
    --arch x86_64,aarch64 \
    --cache-dir "${XWIN_DIR}/.download-cache" \
    splat \
    --include-debug-libs \
    --output "${XWIN_DIR}"

echo "[init_xwin] Generating case-insensitive Clang VFS overlay and .lib symlinks..."
python3 - "${XWIN_DIR}" <<'PY'
import json
import os
import sys

xwin_dir = os.path.abspath(sys.argv[1])

# 1. Build a case-insensitive Clang VFS overlay for all CRT and SDK include trees.
include_roots = [
    os.path.join(xwin_dir, 'crt', 'include'),
    os.path.join(xwin_dir, 'sdk', 'include', 'ucrt'),
    os.path.join(xwin_dir, 'sdk', 'include', 'um'),
    os.path.join(xwin_dir, 'sdk', 'include', 'shared'),
    os.path.join(xwin_dir, 'sdk', 'include', 'winrt'),
    os.path.join(xwin_dir, 'sdk', 'include', 'cppwinrt'),
]

def build_dir_node(path, is_root=False):
    contents = []
    try:
        entries = sorted(os.listdir(path))
    except OSError:
        return None
    for entry in entries:
        full = os.path.join(path, entry)
        if os.path.isdir(full):
            sub = build_dir_node(full, is_root=False)
            if sub is not None:
                contents.append(sub)
        elif os.path.isfile(full):
            contents.append({
                'type': 'file',
                'name': entry,
                'external-contents': full,
            })
    return {
        'type': 'directory',
        'name': path if is_root else os.path.basename(path),
        'contents': contents,
    }

roots = []
for root in include_roots:
    if os.path.isdir(root):
        node = build_dir_node(root, is_root=True)
        if node is not None:
            roots.append(node)

vfs = {
    'version': 0,
    'case-sensitive': False,
    'roots': roots,
}

vfs_path = os.path.join(xwin_dir, 'vfs-overlay.yaml')
with open(vfs_path, 'w', encoding='utf-8') as f:
    json.dump(vfs, f, indent=2)
print(f'[init_xwin] Wrote VFS overlay: {vfs_path} ({len(roots)} include roots)')

# 2. Create lowercase and common PascalCase symlinks for .lib files so lld-link
#    finds libraries regardless of casing in CMakeLists.txt (e.g. Shlwapi, Secur32, D3D12).
lib_dirs = [
    os.path.join(xwin_dir, 'crt', 'lib', 'x86_64'),
    os.path.join(xwin_dir, 'crt', 'lib', 'aarch64'),
    os.path.join(xwin_dir, 'sdk', 'lib', 'ucrt', 'x86_64'),
    os.path.join(xwin_dir, 'sdk', 'lib', 'ucrt', 'aarch64'),
    os.path.join(xwin_dir, 'sdk', 'lib', 'um', 'x86_64'),
    os.path.join(xwin_dir, 'sdk', 'lib', 'um', 'aarch64'),
]

extra_aliases = [
    'Shlwapi', 'Iphlpapi', 'Gdiplus', 'Strmiids', 'Netapi32', 'Mpr',
    'Userenv', 'Version', 'Dwmapi', 'UxTheme', 'Wtsapi32', 'Comctl32',
    'Crypt32', 'Propsys', 'Bcrypt', 'Mscms', 'Authz', 'Dwrite', 'D3D12',
    'SetupAPI', 'Shcore', 'Secur32', 'WinHttp', 'Synchronization',
    'WindowsApp', 'Advapi32', 'Kernel32', 'User32', 'Gdi32', 'Shell32',
    'Ole32', 'OleAut32', 'Ws2_32', 'Winmm', 'Imm32', 'Dbghelp', 'Ncrypt',
    'RuntimeObject', 'UIAutomationCore', 'Comdlg32', 'Winspool', 'Odbc32',
    'Odbccp32', 'Dxgi', 'D3d9', 'D3d11', 'Dxguid', 'Delayimp', 'Dnsapi',
    'Psapi', 'Normaliz',
]

created = 0
for lib_dir in lib_dirs:
    if not os.path.isdir(lib_dir):
        continue
    existing = {}
    for entry in os.listdir(lib_dir):
        existing[entry.lower()] = entry
    # Ensure lowercase symlink exists for every .lib
    for lower, real in list(existing.items()):
        if not lower.endswith('.lib'):
            continue
        if real != lower:
            target = os.path.join(lib_dir, lower)
            if not os.path.lexists(target):
                os.symlink(real, target)
                created += 1
    # Ensure common PascalCase aliases exist
    for alias in extra_aliases:
        alias_lib = alias + '.lib'
        lower = alias_lib.lower()
        if lower in existing:
            target = os.path.join(lib_dir, alias_lib)
            if not os.path.lexists(target):
                os.symlink(existing[lower], target)
                created += 1

print(f'[init_xwin] Created {created} .lib case-alias symlinks')
PY

touch "$STAMP"
echo "[init_xwin] Done."
