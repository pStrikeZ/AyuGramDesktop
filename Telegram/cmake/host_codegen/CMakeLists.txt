# This file is part of Telegram Desktop,
# the official desktop application for the Telegram messaging service.
#
# For license and copyright information please follow this link:
# https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL

cmake_minimum_required(VERSION 3.25)

project(DesktopAppHostCodegen LANGUAGES CXX)

set(DESKTOP_APP_CODEGEN_SOURCE_DIR "" CACHE PATH
    "Path to Telegram/codegen source directory.")
set(DESKTOP_APP_HOST_QT_PATH "" CACHE PATH
    "Installed native Qt directory used to build the code generators.")

if (NOT IS_DIRECTORY "${DESKTOP_APP_CODEGEN_SOURCE_DIR}/codegen")
    message(FATAL_ERROR "DESKTOP_APP_CODEGEN_SOURCE_DIR must point to Telegram/codegen.")
endif()
if (NOT IS_DIRECTORY "${DESKTOP_APP_HOST_QT_PATH}")
    message(FATAL_ERROR "DESKTOP_APP_HOST_QT_PATH must point to an installed native Qt.")
endif()
if (WIN32)
    if (NOT MSVC)
        message(FATAL_ERROR "Host code generators on Windows must be built with MSVC.")
    endif()
    if (NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64)$")
        message(FATAL_ERROR "Host code generators on Windows must be native x64 executables.")
    endif()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(PREPEND CMAKE_PREFIX_PATH "${DESKTOP_APP_HOST_QT_PATH}")
find_package(Qt6 REQUIRED COMPONENTS Core Gui Svg)

set(codegen_root "${DESKTOP_APP_CODEGEN_SOURCE_DIR}")
get_filename_component(lib_base_root "${codegen_root}/../lib_base" REALPATH)
if (NOT IS_DIRECTORY "${lib_base_root}/base")
    message(FATAL_ERROR "Could not locate Telegram/lib_base beside codegen.")
endif()

function(desktop_app_host_target_setup target)
    target_include_directories(${target} PRIVATE
        "${codegen_root}"
        "${lib_base_root}")
    if (MSVC)
        target_compile_options(${target} PRIVATE
            /utf-8
            /permissive-
            /EHsc
            /Zc:__cplusplus)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIG>")
    else()
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    endif()
endfunction()

add_library(codegen_common OBJECT
    "${codegen_root}/codegen/common/basic_tokenized_file.cpp"
    "${codegen_root}/codegen/common/checked_utf8_string.cpp"
    "${codegen_root}/codegen/common/clean_file.cpp"
    "${codegen_root}/codegen/common/cpp_file.cpp"
    "${codegen_root}/codegen/common/logging.cpp")
desktop_app_host_target_setup(codegen_common)
target_link_libraries(codegen_common PUBLIC Qt6::Core)

add_executable(codegen_emoji
    "${codegen_root}/codegen/emoji/data.cpp"
    "${codegen_root}/codegen/emoji/data_old.cpp"
    "${codegen_root}/codegen/emoji/data_read.cpp"
    "${codegen_root}/codegen/emoji/generator.cpp"
    "${codegen_root}/codegen/emoji/main.cpp"
    "${codegen_root}/codegen/emoji/options.cpp"
    "${codegen_root}/codegen/emoji/replaces.cpp")
desktop_app_host_target_setup(codegen_emoji)
target_link_libraries(codegen_emoji PRIVATE codegen_common Qt6::Core Qt6::Gui)

add_executable(codegen_lang
    "${codegen_root}/codegen/lang/generator.cpp"
    "${codegen_root}/codegen/lang/main.cpp"
    "${codegen_root}/codegen/lang/options.cpp"
    "${codegen_root}/codegen/lang/parsed_file.cpp"
    "${codegen_root}/codegen/lang/processor.cpp"
    "${codegen_root}/codegen/lang/subsets.cpp")
desktop_app_host_target_setup(codegen_lang)
target_link_libraries(codegen_lang PRIVATE codegen_common Qt6::Core Qt6::Gui)

add_executable(codegen_style
    "${codegen_root}/codegen/style/generator.cpp"
    "${codegen_root}/codegen/style/main.cpp"
    "${codegen_root}/codegen/style/module.cpp"
    "${codegen_root}/codegen/style/options.cpp"
    "${codegen_root}/codegen/style/parsed_file.cpp"
    "${codegen_root}/codegen/style/processor.cpp"
    "${codegen_root}/codegen/style/render_svg.cpp"
    "${codegen_root}/codegen/style/structure_types.cpp"
    "${lib_base_root}/base/crc32hash.cpp")
desktop_app_host_target_setup(codegen_style)
target_link_libraries(codegen_style PRIVATE codegen_common Qt6::Core Qt6::Gui Qt6::Svg)
