cmake_minimum_required(VERSION 3.25)
project(win_cross_smoke LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(IDL_FILE "${CMAKE_CURRENT_LIST_DIR}/../../../../SourceFiles/platform/win/windows_quiethours.idl")
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
file(MAKE_DIRECTORY "${GEN_DIR}")

add_custom_command(
    OUTPUT "${GEN_DIR}/windows_quiethours_h.h" "${GEN_DIR}/windows_quiethours_i.c"
    COMMAND midl /out "${GEN_DIR}" /h windows_quiethours_h.h /env x64 /notlb "${IDL_FILE}"
    DEPENDS "${IDL_FILE}"
    COMMENT "Running midl wrapper on windows_quiethours.idl"
)

add_executable(smoke WIN32
    main.cpp
    app.rc
    "${GEN_DIR}/windows_quiethours_i.c"
)

target_include_directories(smoke PRIVATE "${GEN_DIR}")
target_compile_definitions(smoke PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(smoke PRIVATE /EHsc /utf-8 /permissive-)
target_link_libraries(smoke PRIVATE User32 Shlwapi Ole32 WindowsApp delayimp)
target_link_options(smoke PRIVATE /DELAYLOAD:shlwapi.dll /IGNORE:4199)
