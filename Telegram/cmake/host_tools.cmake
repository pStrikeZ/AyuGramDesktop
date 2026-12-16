# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

set(DESKTOP_APP_LIBS_LOC "" CACHE PATH
    "Explicit dependency root selected by the build entry point.")
set(DESKTOP_APP_BUILD_TARGET "" CACHE STRING
    "Selected build target key (for example windows-arm64).")
set(DESKTOP_APP_BUILD_MODE "" CACHE STRING
    "Selected build mode (native or cross).")
set(DESKTOP_APP_QT_MAJOR "" CACHE STRING
    "Selected Qt major version.")

if (NOT DESKTOP_APP_LIBS_LOC STREQUAL "")
    get_filename_component(libs_loc "${DESKTOP_APP_LIBS_LOC}" REALPATH)
endif()

# Visual Studio's ARM64 generator runs on the x64 build host, and Linux-to-Windows
# cross builds run on a Linux host; in both cases CMake custom commands must use
# native host code generators and host Qt tools.
set(desktop_app_winarm_x64_cross_host 0)
if (WIN32
    AND build_winarm
    AND DESKTOP_APP_BUILD_MODE STREQUAL "cross"
    AND CMAKE_CROSSCOMPILING
    AND CMAKE_HOST_WIN32
    AND CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64)$")
    set(desktop_app_winarm_x64_cross_host 1)
endif()

set(desktop_app_linux_win_cross_host 0)
if (WIN32 AND CMAKE_HOST_UNIX AND CMAKE_CROSSCOMPILING)
    set(desktop_app_linux_win_cross_host 1)
    # validate_special_target.cmake runs before project() loads the toolchain,
    # so it saw a Linux host and set LINUX=1 / DESKTOP_APP_USE_PANGO=ON.
    set(LINUX 0)
    set(DESKTOP_APP_USE_PACKAGED OFF)
    set(DESKTOP_APP_USE_PANGO OFF CACHE BOOL "" FORCE)
endif()

set(DESKTOP_APP_HOST_CODEGEN_DIR "" CACHE PATH
    "Directory containing native host code generator executables.")
set(DESKTOP_APP_HOST_QT_PATH "" CACHE PATH
    "Installed native host Qt directory used while cross-compiling.")

if ((desktop_app_winarm_x64_cross_host OR desktop_app_linux_win_cross_host) AND NOT DESKTOP_APP_USE_PACKAGED)
    if (DESKTOP_APP_HOST_CODEGEN_DIR STREQUAL "")
        set(DESKTOP_APP_HOST_CODEGEN_DIR "${libs_loc}/host_codegen" CACHE PATH
            "Directory containing native host code generator executables." FORCE)
    endif()

    set(_desktop_app_host_qt_ver "")
    if (DEFINED ENV{QT} AND NOT "$ENV{QT}" STREQUAL "")
        set(_desktop_app_host_qt_ver "$ENV{QT}")
    elseif (DEFINED qt_requested AND NOT "${qt_requested}" STREQUAL "")
        set(_desktop_app_host_qt_ver "${qt_requested}")
    endif()

    if (DESKTOP_APP_HOST_QT_PATH STREQUAL "" AND _desktop_app_host_qt_ver)
        set(DESKTOP_APP_HOST_QT_PATH "${libs_loc}/Qt-${_desktop_app_host_qt_ver}-host"
            CACHE PATH
            "Installed native host Qt directory used while cross-compiling." FORCE)
    endif()

    if (NOT IS_DIRECTORY "${DESKTOP_APP_HOST_QT_PATH}")
        message(FATAL_ERROR
            "The native host Qt '${DESKTOP_APP_HOST_QT_PATH}' is missing. "
            "Prepare host Qt tools before configuring.")
    endif()

    set(QT_HOST_PATH "${DESKTOP_APP_HOST_QT_PATH}" CACHE PATH
        "Installed Qt host directory path, used for cross compiling." FORCE)
endif()

# Qt's -force-debug-info configuration calls the optimized build
# RelWithDebInfo rather than Release. This variable initializes imported Qt
# targets while find_package() creates them; desktop_app_finalize_host_qt_tools()
# clears it immediately afterwards so external libraries keep Release.
if (WIN32 AND (build_winarm OR desktop_app_linux_win_cross_host))
    set(CMAKE_MAP_IMPORTED_CONFIG_RELEASE RelWithDebInfo Release)
endif()

function(desktop_app_finalize_host_qt_tools)
    if (desktop_app_winarm_x64_cross_host)
        # The Windows x64-to-ARM64 cross build supplies these executable tools
        # from the x64 host Qt, which is deliberately built only as Debug.
        foreach (qt_host_tool
            Qt6::syncqt
            Qt6::moc
            Qt6::rcc
            Qt6::tracepointgen
            Qt6::tracegen
            Qt6::cmake_automoc_parser
            Qt6::qlalr
            Qt6::qtpaths
            Qt6::androiddeployqt
            Qt6::androidtestrunner
            Qt6::wasmdeployqt
            Qt6::windeployqt
            Qt6::qmake
        )
            if (TARGET ${qt_host_tool})
                set_property(
                    TARGET ${qt_host_tool}
                    PROPERTY MAP_IMPORTED_CONFIG_RELEASE Debug)
            endif()
        endforeach()
    endif()

    if (WIN32 AND (build_winarm OR desktop_app_linux_win_cross_host))
        unset(CMAKE_MAP_IMPORTED_CONFIG_RELEASE PARENT_SCOPE)
    endif()
endfunction()

if (desktop_app_winarm_x64_cross_host OR desktop_app_linux_win_cross_host)
    function(desktop_app_import_host_codegen)
        foreach (tool codegen_emoji codegen_lang codegen_style)
            if (desktop_app_linux_win_cross_host)
                set(tool_path "${DESKTOP_APP_HOST_CODEGEN_DIR}/${tool}")
            else()
                set(tool_path "${DESKTOP_APP_HOST_CODEGEN_DIR}/Debug/${tool}.exe")
            endif()
            if (NOT EXISTS "${tool_path}")
                message(FATAL_ERROR
                    "The native host code generator '${tool_path}' is missing. "
                    "Prepare host_codegen before configuring.")
            endif()
            if (NOT TARGET ${tool})
                add_executable(${tool} IMPORTED GLOBAL)
                set_target_properties(${tool} PROPERTIES
                    IMPORTED_LOCATION "${tool_path}")
            endif()
        endforeach()
    endfunction()
endif()
