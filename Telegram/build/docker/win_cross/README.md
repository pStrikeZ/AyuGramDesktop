# Cross-Building Windows ARM64 / x64 on Linux

This directory provides a self-contained Docker toolchain (`clang-cl` + `lld-link` + `llvm-lib` + `llvm-rc` + `xwin` + `cargo-xwin`) to cross-compile Windows `arm64` and `x64` `AyuGram.exe` binaries on Linux without Windows, Visual Studio, or MSYS2.

## Prerequisites

- Linux host with Docker (`docker` CLI accessible by the current user)
- At least 16 GB RAM (8+ CPU cores recommended)
- Persistent cache directory with ~40–60 GB free per architecture (default: `out/win-cross-cache`, override via `WIN_CROSS_CACHE_DIR`)

## Build Steps

### 1. Build the Docker image

```bash
Telegram/build/docker/win_cross/run.sh --build-image
```

### 2. Fetch MSVC CRT & Windows SDK (`xwin`)

Downloads the MSVC CRT and Windows SDK for both `x86_64` and `aarch64`, builds the case-insensitive VFS overlay (`vfs-overlay.yaml`), and generates `.lib` casing symlinks:

```bash
Telegram/build/docker/win_cross/run.sh bash Telegram/build/docker/win_cross/init_xwin.sh
```

### 3. Build Linux native host tools (shared by `arm64` and `x64`)

Builds native Linux Qt 6.12.0 host tools (`moc`, `rcc`, `qsb`) and Telegram code generators (`codegen_emoji`, `codegen_lang`, `codegen_style`, `zxcvbn_dictgen`, `zxcvbn_translit`):

```bash
Telegram/build/docker/win_cross/run.sh python3 Telegram/build/docker/win_cross/build_host_tools.py
```

### 4. Build Windows third-party dependencies

Each stage is stamped under `<cache>/stamps/<arch>/*.done` and skipped on reruns (use `--only <stage> --force` to rebuild a single stage):

```bash
# Windows ARM64
Telegram/build/docker/win_cross/run.sh python3 Telegram/build/docker/win_cross/prepare_win_cross.py --arch arm64

# Windows x64 (includes qt6_windows7 + tg_angle)
Telegram/build/docker/win_cross/run.sh python3 Telegram/build/docker/win_cross/prepare_win_cross.py --arch x64
```

### 5. Build `AyuGram.exe`

```bash
# Windows ARM64 -> out/windows-arm64-linux-cross/AyuGram.exe
Telegram/build/docker/win_cross/run.sh bash Telegram/build/docker/win_cross/build_win_cross.sh --arch arm64

# Windows x64 -> out/windows-x64-linux-cross/AyuGram.exe
Telegram/build/docker/win_cross/run.sh bash Telegram/build/docker/win_cross/build_win_cross.sh --arch x64
```

Optional flags for `build_win_cross.sh`:
- `--jobs N`: override compile parallelism (default: `7`, link pool locked to `1`)
- `--api-id ID` / `--api-hash HASH`: override Telegram API credentials

## Verification

Verify the output PE architecture and confirm static `/MT` CRT (no dynamic `VCRUNTIME140.dll` / `MSVCP140.dll` imports):

```bash
Telegram/build/docker/win_cross/run.sh llvm-readobj --file-headers out/windows-arm64-linux-cross/AyuGram.exe
Telegram/build/docker/win_cross/run.sh llvm-readobj --coff-imports out/windows-arm64-linux-cross/AyuGram.exe | grep -iE "vcruntime|msvcp|ucrtbase|api-ms-win-crt"
```

## Notes & Key Design Decisions

- **Static `/MT` CRT & Release-only**: matches upstream distribution; `DESKTOP_APP_ENABLE_LTO=OFF`, `DESKTOP_APP_DISABLE_AUTOUPDATE=ON`, `DESKTOP_APP_DISABLE_CRASH_REPORTS=ON`.
- **ANGLE**: disabled on `arm64` (matches upstream); enabled via `tg_angle` + `qt6_windows7` on `x64`.
- **`rpl` type-erasure (`clang_cl_compat.h`)**: `clang-cl` uses the Microsoft C++ ABI name mangler without defining `COMPILER_MSVC`. Defining `RPL_PRODUCER_TYPE_ERASED_ALWAYS` and `RPL_CONSUMER_TYPE_ERASED_ALWAYS` in `clang_cl_compat.h` matches real MSVC behavior and prevents exponential name-mangling blowups on nested `rpl::combine` chains.
- **Submodule patches (`patches/`)**: `build_win_cross.sh` idempotently ensures the minimal Clang C++20 conformance patches (`lib_webview_clang_cl.patch`, `lib_ui_clang_cl.patch`) are applied before configuring.
- **Output artifacts**: `AyuGram.exe` runs standalone; copy `modules/<arch>/TelegramWidgetHelper.exe` alongside it if interactive widgets (`twidget`) are needed.
