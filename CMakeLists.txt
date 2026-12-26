cmake_minimum_required(VERSION 3.25)
list(APPEND CMAKE_MODULE_PATH
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/deps"
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/packaging")
include(cmake/Version.cmake)
project(driscord VERSION ${DRISCORD_VERSION_CORE} LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not allowed. Use: cmake -S . -B build")
endif()

option(BUILD_CORE "Build the core library" ON)
option(BUILD_TESTS "Build tests" OFF)
option(BUILD_QT_CLIENT "Build the Qt/QML client" OFF)
option(BUILD_WEB_CLIENT "Build the standalone browser client with Emscripten" OFF)
option(DRISCORD_ALLOW_LOCAL_ACTIVITIES
    "Allow HTTP activity applications on loopback for local development" OFF)
option(DRISCORD_ENABLE_PACKAGING "Create a portable client package" OFF)
option(DRISCORD_COVERAGE
    "Instrument with -fprofile-instr-generate/-fcoverage-mapping" OFF)
set(DRISCORD_SANITIZE "" CACHE STRING
    "Comma-separated -fsanitize= list applied to the whole tree")

include(cmake/DriscordHelpers.cmake)
include(cmake/ReproducibleBuild.cmake)

configure_file(cmake/version.hpp.in
    "${CMAKE_BINARY_DIR}/generated/driscord/version.hpp" @ONLY)
message(STATUS "Driscord version: ${DRISCORD_VERSION_DISPLAY}")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    # Dead-code/data elimination and identical COMDAT folding in Release builds.
    add_compile_options("$<$<CONFIG:Release>:/Gy>" "$<$<CONFIG:Release>:/Gw>")
    add_link_options("$<$<CONFIG:Release>:/OPT:REF>" "$<$<CONFIG:Release>:/OPT:ICF>")
elseif(APPLE)
    add_compile_options(
        "$<$<CONFIG:Release>:-ffunction-sections>"
        "$<$<CONFIG:Release>:-fdata-sections>"
        "$<$<CONFIG:Release>:-fvisibility=hidden>"
        "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX,OBJCXX>>:-fvisibility-inlines-hidden>")
    add_link_options("$<$<CONFIG:Release>:-Wl,-dead_strip>")
elseif(NOT EMSCRIPTEN)
    add_compile_options(
        "$<$<CONFIG:Release>:-ffunction-sections>"
        "$<$<CONFIG:Release>:-fdata-sections>"
        "$<$<CONFIG:Release>:-fvisibility=hidden>"
        "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX,OBJCXX>>:-fvisibility-inlines-hidden>")
    add_link_options("$<$<CONFIG:Release>:-Wl,--gc-sections>")
    if(ANDROID)
        add_link_options("$<$<CONFIG:Release>:-Wl,--icf=safe>")
    endif()
endif()
if(EMSCRIPTEN)
    # reflect-cpp catches a discriminator mismatch before trying the next variant type.
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fexceptions>)
    add_link_options(-fexceptions)
endif()
if(EMSCRIPTEN AND BUILD_QT_CLIENT)
    message(FATAL_ERROR "The Qt WebAssembly client was removed; use the standalone browser client")
endif()
if(ANDROID)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    # The NDK adds -g to every configuration, including Release.
    add_compile_options("$<$<CONFIG:Release>:-g0>")
endif()
# No C++ modules here. The scan would run clang-scan-deps, which on nix is the
# unwrapped binary and cannot find the libc/libstdc++ headers.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(DRISCORD_SANITIZE)
    if(DRISCORD_SANITIZE MATCHES "thread" AND DRISCORD_SANITIZE MATCHES "address")
        message(FATAL_ERROR "ThreadSanitizer and AddressSanitizer exclude each "
            "other: configure them as separate trees")
    endif()
    # Line tables only: reports name file:line without full debug info.
    add_compile_options(-fsanitize=${DRISCORD_SANITIZE}
        -fno-sanitize-recover=undefined -fno-omit-frame-pointer
        -gline-tables-only)
    add_link_options(-fsanitize=${DRISCORD_SANITIZE})
    if(BUILD_CORE)
        # UBSan's vptr check needs RTTI in every unit that emits a vtable;
        # libwebrtc.a and driscord_webrtc_backend have none, so with the core
        # linked it reports every virtual call from instrumented code as an
        # invalid vptr.
        add_compile_options(-fno-sanitize=vptr)
    endif()
endif()

if(DRISCORD_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "DRISCORD_COVERAGE requires Clang (llvm-cov)")
    endif()
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
    add_link_options(-fprofile-instr-generate)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Qt6::Gui pulls WrapOpenGL::WrapOpenGL -> OpenGL::GL. With CMake's default
    # GLVND preference that expands to libOpenGL.so.0 + libGLX.so.0, which are
    # absent on minimal Linux desktops (Qt6 itself only links libGL.so.1 and
    # libEGL.so.1). Use LEGACY and --as-needed (lld defaults to --no-as-needed)
    # so unused GL/system libraries are omitted from DT_NEEDED.
    set(OpenGL_GL_PREFERENCE LEGACY)
    add_link_options(-Wl,--as-needed)
endif()

if(BUILD_CORE AND NOT EMSCRIPTEN)
    include(cmake/deps/GoogleWebRTC.cmake)
endif()

if(MSVC)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

include(FetchContent)

set(FMT_MODULE OFF CACHE BOOL "" FORCE)
driscord_fetch(fmt 8b852bb5aa6e7d8564f9e81394055395dd1d1936d38dfd3a17792a02bebd7af0
    https://github.com/fmtlib/fmt/archive/refs/tags/12.2.0.tar.gz)
FetchContent_MakeAvailable(fmt)
set_target_properties(fmt-c PROPERTIES EXCLUDE_FROM_ALL TRUE)

set(REFLECTCPP_JSON ON CACHE BOOL "" FORCE)
set(REFLECTCPP_USE_BUNDLED_DEPENDENCIES ON CACHE BOOL "" FORCE)
set(REFLECTCPP_USE_STD_EXPECTED OFF CACHE BOOL "" FORCE)
set(REFLECTCPP_USE_VCPKG OFF CACHE BOOL "" FORCE)
set(REFLECTCPP_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(REFLECTCPP_INSTALL OFF CACHE BOOL "" FORCE)
driscord_fetch(reflectcpp de74d3793fd3dde9105ebe0f40bffb28df7009d59e0714389e4d29fcb46a1a3f
    https://github.com/getml/reflect-cpp/archive/refs/tags/v0.25.0.tar.gz SYSTEM)
FetchContent_MakeAvailable(reflectcpp)
# Three translation units do not repay a precompiled header, which only costs
# ccache its hits.
set_target_properties(reflectcpp PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)

if(BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(shared)
if(NOT EMSCRIPTEN)
    include(cmake/deps/WasmImageDecoder.cmake)
endif()

# client/: the core (client/core) and, with BUILD_QT_CLIENT, the Qt
# application over it and the application's tests (client/tests/app).
if(BUILD_QT_CLIENT)
    include(cmake/ClientBuildConfig.cmake)
    if(NOT ANDROID AND NOT IOS AND NOT EMSCRIPTEN)
        include(cmake/deps/CefActivities.cmake)
    endif()
endif()
if(BUILD_WEB_CLIENT)
    if(NOT EMSCRIPTEN OR BUILD_QT_CLIENT OR BUILD_CORE)
        message(FATAL_ERROR "Use the web preset in a standalone Emscripten build tree")
    endif()
    add_subdirectory(client/api)
    add_subdirectory(client/web)
elseif(BUILD_CORE)
    add_subdirectory(client)
endif()

if(BUILD_TESTS AND BUILD_CORE AND NOT BUILD_QT_CLIENT AND NOT EMSCRIPTEN)
    include(cmake/DriscordTesting.cmake)
    add_subdirectory(client/tests/core)
    add_subdirectory(client/tests/api)
endif()

if(DRISCORD_ENABLE_PACKAGING)
    include(cmake/packaging/Packaging.cmake)
endif()
