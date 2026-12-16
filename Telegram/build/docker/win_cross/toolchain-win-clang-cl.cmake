# CMake toolchain file for cross-compiling Windows x64 / ARM64 on Linux
# using clang-cl + lld-link + llvm-lib + llvm-rc + xwin SDK.

if (NOT DEFINED WIN_CROSS_ARCH OR WIN_CROSS_ARCH STREQUAL "")
    if (DEFINED ENV{WIN_CROSS_ARCH} AND NOT "$ENV{WIN_CROSS_ARCH}" STREQUAL "")
        set(WIN_CROSS_ARCH "$ENV{WIN_CROSS_ARCH}" CACHE STRING "Target Windows architecture (x64 or arm64)")
    else()
        set(WIN_CROSS_ARCH "x64" CACHE STRING "Target Windows architecture (x64 or arm64)")
    endif()
endif()

if (NOT DEFINED XWIN_DIR OR XWIN_DIR STREQUAL "")
    if (DEFINED ENV{XWIN_DIR} AND NOT "$ENV{XWIN_DIR}" STREQUAL "")
        set(XWIN_DIR "$ENV{XWIN_DIR}" CACHE PATH "xwin splat directory")
    else()
        set(XWIN_DIR "/cache/xwin" CACHE PATH "xwin splat directory")
    endif()
endif()

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_VERSION 10.0)

list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
    WIN_CROSS_ARCH
    XWIN_DIR
    WIN_CROSS_EXTRA_C_FLAGS
    WIN_CROSS_EXTRA_CXX_FLAGS
)

if (WIN_CROSS_ARCH STREQUAL "arm64")
    set(CMAKE_SYSTEM_PROCESSOR ARM64)
    set(_clang_target "aarch64-pc-windows-msvc")
    set(_xwin_arch "aarch64")
    set(_lld_machine "arm64")
elseif (WIN_CROSS_ARCH STREQUAL "x64")
    set(CMAKE_SYSTEM_PROCESSOR AMD64)
    set(_clang_target "x86_64-pc-windows-msvc")
    set(_xwin_arch "x86_64")
    set(_lld_machine "x64")
else()
    message(FATAL_ERROR "Unsupported WIN_CROSS_ARCH='${WIN_CROSS_ARCH}' (expected x64 or arm64)")
endif()

set(CMAKE_C_COMPILER clang-cl)
set(CMAKE_CXX_COMPILER clang-cl)
set(CMAKE_LINKER lld-link)
set(CMAKE_AR llvm-lib)
set(CMAKE_RC_COMPILER llvm-rc)
set(CMAKE_MT llvm-mt)
set(CMAKE_ASM_MASM_COMPILER llvm-ml)

set(CMAKE_C_COMPILER_TARGET ${_clang_target})
set(CMAKE_CXX_COMPILER_TARGET ${_clang_target})
set(CMAKE_ASM_COMPILER_TARGET ${_clang_target})

set(_xwin_includes
    "/imsvc\"${XWIN_DIR}/crt/include\""
    "/imsvc\"${XWIN_DIR}/sdk/include/ucrt\""
    "/imsvc\"${XWIN_DIR}/sdk/include/um\""
    "/imsvc\"${XWIN_DIR}/sdk/include/shared\""
    "/imsvc\"${XWIN_DIR}/sdk/include/winrt\""
    "/imsvc\"${XWIN_DIR}/sdk/include/cppwinrt\""
)
string(JOIN " " _xwin_include_flags ${_xwin_includes})

set(_vfs_flag "")
if (EXISTS "${XWIN_DIR}/vfs-overlay.yaml")
    set(_vfs_flag "-Xclang -ivfsoverlay -Xclang \"${XWIN_DIR}/vfs-overlay.yaml\"")
endif()

set(_common_compile_flags
    "--target=${_clang_target} ${_vfs_flag} ${_xwin_include_flags} -Wno-unused-command-line-argument -Wno-microsoft-include"
)

set(CMAKE_C_FLAGS_INIT "${_common_compile_flags} ${WIN_CROSS_EXTRA_C_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${_common_compile_flags} ${WIN_CROSS_EXTRA_CXX_FLAGS}")

set(_xwin_libpaths
    "/libpath:\"${XWIN_DIR}/crt/lib/${_xwin_arch}\""
    "/libpath:\"${XWIN_DIR}/sdk/lib/ucrt/${_xwin_arch}\""
    "/libpath:\"${XWIN_DIR}/sdk/lib/um/${_xwin_arch}\""
)
string(JOIN " " _xwin_libpath_flags ${_xwin_libpaths})

set(_common_link_flags "/machine:${_lld_machine} ${_xwin_libpath_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_common_link_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_common_link_flags}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_common_link_flags}")

set(CMAKE_RC_FLAGS_INIT
    "/I \"${XWIN_DIR}/crt/include\" /I \"${XWIN_DIR}/sdk/include/ucrt\" /I \"${XWIN_DIR}/sdk/include/um\" /I \"${XWIN_DIR}/sdk/include/shared\""
)

# Host programs (python3, nasm, midl, nuget, host Qt tools) live on Linux.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
