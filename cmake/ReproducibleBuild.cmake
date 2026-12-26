# Deterministic / reproducible build flags so identical source commits built
# with the same preset and toolchain produce bit-for-bit identical binaries,
# static archives, and packages regardless of build directory or clock.

option(DRISCORD_REPRODUCIBLE_BUILD
    "Enable deterministic/reproducible build flags" ON)

if(NOT DRISCORD_REPRODUCIBLE_BUILD)
    return()
endif()

include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

# Probe compiler flags without requiring a full link step (important for
# cross-compilation and Emscripten toolchains).
set(_driscord_saved_try_compile_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

file(REAL_PATH "${CMAKE_SOURCE_DIR}" _driscord_real_source_dir)
file(REAL_PATH "${CMAKE_BINARY_DIR}" _driscord_real_binary_dir)

if(MSVC)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        # clang-cl + lld-link
        check_cxx_compiler_flag("-ffile-prefix-map=/a=/b" DRISCORD_HAS_FILE_PREFIX_MAP)
        if(DRISCORD_HAS_FILE_PREFIX_MAP)
            add_compile_options(
                "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=/src"
                "-ffile-prefix-map=${CMAKE_BINARY_DIR}=/build")
            if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
                add_compile_options("-ffile-prefix-map=${_driscord_real_source_dir}=/src")
            endif()
            if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
                add_compile_options("-ffile-prefix-map=${_driscord_real_binary_dir}=/build")
            endif()
        else()
            check_cxx_compiler_flag("-fmacro-prefix-map=/a=/b" DRISCORD_HAS_MACRO_PREFIX_MAP)
            if(DRISCORD_HAS_MACRO_PREFIX_MAP)
                add_compile_options(
                    "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}=/src"
                    "-fmacro-prefix-map=${CMAKE_BINARY_DIR}=/build")
                if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
                    add_compile_options("-fmacro-prefix-map=${_driscord_real_source_dir}=/src")
                endif()
                if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
                    add_compile_options("-fmacro-prefix-map=${_driscord_real_binary_dir}=/build")
                endif()
            endif()
            check_cxx_compiler_flag("-fdebug-prefix-map=/a=/b" DRISCORD_HAS_DEBUG_PREFIX_MAP)
            if(DRISCORD_HAS_DEBUG_PREFIX_MAP)
                add_compile_options(
                    "-fdebug-prefix-map=${CMAKE_SOURCE_DIR}=/src"
                    "-fdebug-prefix-map=${CMAKE_BINARY_DIR}=/build")
                if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
                    add_compile_options("-fdebug-prefix-map=${_driscord_real_source_dir}=/src")
                endif()
                if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
                    add_compile_options("-fdebug-prefix-map=${_driscord_real_binary_dir}=/build")
                endif()
            endif()
        endif()

        check_cxx_compiler_flag("-ffile-compilation-dir=/build" DRISCORD_HAS_FILE_COMPILATION_DIR)
        if(DRISCORD_HAS_FILE_COMPILATION_DIR)
            add_compile_options("-ffile-compilation-dir=/build")
        else()
            check_cxx_compiler_flag("-fdebug-compilation-dir=/build" DRISCORD_HAS_DEBUG_COMPILATION_DIR)
            if(DRISCORD_HAS_DEBUG_COMPILATION_DIR)
                add_compile_options("-fdebug-compilation-dir=/build")
            endif()
        endif()

        add_compile_options(/Brepro)
        # /Brepro zeroes the PE timestamp and emits a deterministic PDB GUID.
        add_link_options(/Brepro /PDBALTPATH:%_PDB%)
    else()
        # Pure MSVC (cl.exe + link.exe)
        add_compile_options(
            /experimental:deterministic
            "/pathmap:${CMAKE_SOURCE_DIR}=/src"
            "/pathmap:${CMAKE_BINARY_DIR}=/build")
        if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
            add_compile_options("/pathmap:${_driscord_real_source_dir}=/src")
        endif()
        if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
            add_compile_options("/pathmap:${_driscord_real_binary_dir}=/build")
        endif()
        add_link_options(/Brepro /PDBALTPATH:%_PDB%)
    endif()
else()
    # Clang / GCC / MinGW / Android / Emscripten
    check_cxx_compiler_flag("-ffile-prefix-map=/a=/b" DRISCORD_HAS_FILE_PREFIX_MAP)
    if(DRISCORD_HAS_FILE_PREFIX_MAP)
        add_compile_options(
            "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=/src"
            "-ffile-prefix-map=${CMAKE_BINARY_DIR}=/build")
        if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
            add_compile_options("-ffile-prefix-map=${_driscord_real_source_dir}=/src")
        endif()
        if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
            add_compile_options("-ffile-prefix-map=${_driscord_real_binary_dir}=/build")
        endif()
    else()
        check_cxx_compiler_flag("-fdebug-prefix-map=/a=/b" DRISCORD_HAS_DEBUG_PREFIX_MAP)
        if(DRISCORD_HAS_DEBUG_PREFIX_MAP)
            add_compile_options(
                "-fdebug-prefix-map=${CMAKE_SOURCE_DIR}=/src"
                "-fdebug-prefix-map=${CMAKE_BINARY_DIR}=/build")
            if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
                add_compile_options("-fdebug-prefix-map=${_driscord_real_source_dir}=/src")
            endif()
            if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
                add_compile_options("-fdebug-prefix-map=${_driscord_real_binary_dir}=/build")
            endif()
        endif()
        check_cxx_compiler_flag("-fmacro-prefix-map=/a=/b" DRISCORD_HAS_MACRO_PREFIX_MAP)
        if(DRISCORD_HAS_MACRO_PREFIX_MAP)
            add_compile_options(
                "-fmacro-prefix-map=${CMAKE_SOURCE_DIR}=/src"
                "-fmacro-prefix-map=${CMAKE_BINARY_DIR}=/build")
            if(NOT _driscord_real_source_dir STREQUAL CMAKE_SOURCE_DIR)
                add_compile_options("-fmacro-prefix-map=${_driscord_real_source_dir}=/src")
            endif()
            if(NOT _driscord_real_binary_dir STREQUAL CMAKE_BINARY_DIR)
                add_compile_options("-fmacro-prefix-map=${_driscord_real_binary_dir}=/build")
            endif()
        endif()
    endif()

    check_cxx_compiler_flag("-ffile-compilation-dir=/build" DRISCORD_HAS_FILE_COMPILATION_DIR)
    if(DRISCORD_HAS_FILE_COMPILATION_DIR)
        add_compile_options("-ffile-compilation-dir=/build")
    else()
        check_cxx_compiler_flag("-fdebug-compilation-dir=/build" DRISCORD_HAS_DEBUG_COMPILATION_DIR)
        if(DRISCORD_HAS_DEBUG_COMPILATION_DIR)
            add_compile_options("-fdebug-compilation-dir=/build")
        endif()
    endif()
endif()

if(DEFINED _driscord_saved_try_compile_type AND NOT _driscord_saved_try_compile_type STREQUAL "")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_driscord_saved_try_compile_type}")
else()
    unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
endif()
unset(_driscord_saved_try_compile_type)
unset(_driscord_real_source_dir)
unset(_driscord_real_binary_dir)

# Linker and archive determinism
if(APPLE)
    check_linker_flag(CXX "LINKER:-reproducible" DRISCORD_HAS_LD_REPRODUCIBLE)
    if(DRISCORD_HAS_LD_REPRODUCIBLE)
        add_link_options("LINKER:-reproducible")
    else()
        check_linker_flag(CXX "LINKER:-no_uuid" DRISCORD_HAS_LD_NO_UUID)
        if(DRISCORD_HAS_LD_NO_UUID)
            add_link_options("LINKER:-no_uuid")
        endif()
    endif()
elseif(NOT WIN32 AND NOT EMSCRIPTEN)
    # Linux / Android ELF: deterministic content-based build ID.
    add_link_options("-Wl,--build-id=sha1")

    # Deterministic static archives: zero member timestamps, UIDs, and GIDs.
    set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> qcD <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> qD <TARGET> <LINK_FLAGS> <OBJECTS>")
    set(CMAKE_CXX_ARCHIVE_APPEND "<CMAKE_AR> qD <TARGET> <LINK_FLAGS> <OBJECTS>")
    if(CMAKE_RANLIB AND NOT CMAKE_RANLIB STREQUAL ":")
        set(CMAKE_C_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
        set(CMAKE_CXX_ARCHIVE_FINISH "<CMAKE_RANLIB> -D <TARGET>")
    endif()
endif()
