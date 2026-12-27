include("${CMAKE_CURRENT_LIST_DIR}/VerifyPackageCommon.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/../deps/LinuxSystemLibraries.cmake")
driscord_require_variables("pre-build script" CPACK_TEMPORARY_INSTALL_DIRECTORY)
driscord_find_staged_file(_driscord_executable
    "${CPACK_TEMPORARY_INSTALL_DIRECTORY}" bin/driscord_client
    bin/driscord_client)
get_filename_component(_driscord_bin_dir "${_driscord_executable}" DIRECTORY)
get_filename_component(_driscord_package_root "${_driscord_bin_dir}" DIRECTORY)
driscord_run_checked(_driscord_runtime "Verify Linux runtime"
    "${CPACK_DRISCORD_PYTHON3}" "${CMAKE_CURRENT_LIST_DIR}/../../scripts/prepare_linux_package.py"
    "${_driscord_package_root}")

driscord_require_paths("${_driscord_package_root}" ""
    driscord
    AppRun
    bin/driscord_codec_probe
    bin/proxy/sing-box
    bin/proxy/LICENSE
    driscord.desktop
    driscord.svg
    .DirIcon
    README.txt
    lib/libQt6Widgets.so.6
    lib/libsecret-1.so.0
    lib/libQt6QuickEffects.so.6
    lib/libQt6WebSockets.so.6
    lib/libQt6XcbQpa.so.6
    lib/libQt6WaylandClient.so.6
    lib/libxcb-cursor.so.0
    lib/libxcb-util.so.1
    lib/libxcb-icccm.so.4
    lib/libxcb-image.so.0
    lib/libxcb-keysyms.so.1
    lib/libxcb-randr.so.0
    lib/libxcb-render.so.0
    lib/libxcb-render-util.so.0
    lib/libxcb-shape.so.0
    lib/libxcb-shm.so.0
    lib/libxcb-sync.so.1
    lib/libxcb-xfixes.so.0
    lib/libxcb-xkb.so.1
    lib/libxkbcommon.so.0
    lib/libxkbcommon-x11.so.0
    lib/libavcodec.so.61
    lib/libavutil.so.59
    lib/libswresample.so.5
    lib/libQt6FFmpegStub-va.so.2
    lib/libQt6FFmpegStub-va-drm.so.2
    qml/QtQuick/Effects/qmldir
    plugins/platforms/libqoffscreen.so
    plugins/platforms/libqminimal.so
    plugins/platforms/libqxcb.so
    plugins/platforms/libqwayland.so
    plugins/xcbglintegrations/libqxcb-egl-integration.so
    plugins/wayland-graphics-integration-client/libqt-plugin-wayland-egl.so
    plugins/wayland-shell-integration/libxdg-shell.so
    plugins/multimedia/libffmpegmediaplugin.so
    plugins/imageformats/libqgif.so
    plugins/imageformats/libqjpeg.so
    plugins/tls/libqopensslbackend.so)

driscord_require_paths("${_driscord_package_root}" ""
    bin/cef/driscord_cef_helper
    bin/cef/libcef.so
    bin/cef/chrome-sandbox
    bin/cef/resources.pak
    bin/cef/icudtl.dat
    bin/cef/locales/en-US.pak
    bin/cef/v8_context_snapshot.bin
    bin/cef/chrome_100_percent.pak
    bin/cef/chrome_200_percent.pak
    bin/cef/CEF-LICENSE.txt)

# Early CEF startup can resolve resources next to libcef, before the explicit
# bin/cef resources_dir_path is installed by CefInitialize.
driscord_require_paths("${_driscord_package_root}" ""
    lib/libcef.so
    lib/icudtl.dat
    lib/resources.pak
    lib/chrome_100_percent.pak
    lib/chrome_200_percent.pak
    lib/v8_context_snapshot.bin
    lib/locales/en-US.pak)

driscord_qt_forbidden_paths(LINUX _driscord_forbidden_paths)
driscord_require_paths("${_driscord_package_root}" ""
    lib/libatk-1.0.so.0 lib/libatk-bridge-2.0.so.0
    lib/libatspi.so.0 lib/libcups.so.2 lib/libcairo.so.2)
foreach(_soname IN LISTS DRISCORD_CEF_BUNDLED_SONAMES)
    driscord_require_paths("${_driscord_package_root}" "" "lib/${_soname}")
    if(IS_SYMLINK "${_driscord_package_root}/lib/${_soname}")
        message(FATAL_ERROR "CEF dependency must be a file inside the package: ${_soname}")
    endif()
endforeach()
driscord_forbid_paths("${_driscord_package_root}" ""
    ${_driscord_forbidden_paths})
# The host's Mesa and VA-API drivers can require newer Wayland/libva ABI than
# the build host has (e.g. Intel iHD __vaDriverInit_1_24 vs Debian 12 libva 1.17).
# Reject SONAME links and versioned copies, including stale staging artifacts.
driscord_forbid_leftovers("${_driscord_package_root}"
    "/libwayland-(client|cursor|egl)[.]so([.][0-9]+)*$"
    "Host Wayland libraries")
driscord_forbid_leftovers("${_driscord_package_root}"
    "/libva(-(drm|x11|wayland|glx))?[.]so([.][0-9]+)*$"
    "Host VA-API libraries")
driscord_forbid_leftovers("${_driscord_package_root}"
    "/libvulkan[.]so([.][0-9]+)*$"
    "Host Vulkan loader")

find_program(_driscord_readelf NAMES readelf REQUIRED)
find_program(_driscord_ldd NAMES ldd REQUIRED)

driscord_probe_version(_driscord_version_output
    "${_driscord_package_root}/driscord" "Packaged launcher")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env LD_DEBUG=libs
        "${_driscord_package_root}/AppRun" --version
    RESULT_VARIABLE _driscord_loader_result
    OUTPUT_VARIABLE _driscord_loader_output
    ERROR_VARIABLE _driscord_loader_error)
if(NOT _driscord_loader_result EQUAL 0)
    message(FATAL_ERROR
        "Packaged launcher failed its loader probe: "
        "${_driscord_loader_output}${_driscord_loader_error}")
endif()
if(_driscord_loader_error MATCHES "calling init: [^\n]*/libcef[.]so")
    message(FATAL_ERROR "Packaged client loads libcef.so at startup")
endif()
function(_driscord_assert_ldd_bundled ldd_output soname expected_path context)
    string(REGEX REPLACE "([][+.*()?^$|\\\\])" "\\\\\\1" _escaped_soname "${soname}")
    if(NOT ldd_output MATCHES "${_escaped_soname}[ \t]+=>[ \t]+([^ \t\r\n]+)")
        message(FATAL_ERROR "${context} did not resolve bundled ${soname}:\n${ldd_output}")
    endif()
    set(_resolved "${CMAKE_MATCH_1}")
    cmake_path(NORMAL_PATH _resolved)
    set(_expected "${expected_path}")
    cmake_path(NORMAL_PATH _expected)
    if(NOT _resolved STREQUAL _expected)
        message(FATAL_ERROR
            "${context} resolved ${soname} to ${_resolved} instead of ${_expected}:\n"
            "${ldd_output}")
    endif()
endfunction()

driscord_run_checked(_driscord_helper_dependencies "Packaged CEF helper dependencies"
    "${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
    "${_driscord_ldd}" "${_driscord_bin_dir}/cef/driscord_cef_helper")
foreach(_soname IN LISTS DRISCORD_CEF_BUNDLED_SONAMES)
    _driscord_assert_ldd_bundled("${_driscord_helper_dependencies}"
        "${_soname}"
        "${_driscord_package_root}/lib/${_soname}"
        "Packaged CEF helper")
endforeach()

driscord_run_checked(_driscord_qxcb_dependencies "Packaged Qt XCB plugin dependencies"
    "${CMAKE_COMMAND}" -E env --unset=LD_LIBRARY_PATH
    "${_driscord_ldd}" "${_driscord_package_root}/plugins/platforms/libqxcb.so")
if(_driscord_qxcb_dependencies MATCHES "not found")
    message(FATAL_ERROR
        "Unresolved dependency in plugins/platforms/libqxcb.so:\n"
        "${_driscord_qxcb_dependencies}")
endif()
foreach(_driscord_xcb_soname IN ITEMS
        libQt6XcbQpa.so.6
        libxcb-cursor.so.0
        libxcb-icccm.so.4
        libxcb-image.so.0
        libxcb-keysyms.so.1
        libxcb-randr.so.0
        libxcb-render.so.0
        libxcb-render-util.so.0
        libxcb-shape.so.0
        libxcb-shm.so.0
        libxcb-sync.so.1
        libxcb-util.so.1
        libxcb-xfixes.so.0
        libxcb-xkb.so.1
        libxkbcommon.so.0
        libxkbcommon-x11.so.0)
    _driscord_assert_ldd_bundled("${_driscord_qxcb_dependencies}"
        "${_driscord_xcb_soname}"
        "${_driscord_package_root}/lib/${_driscord_xcb_soname}"
        "Packaged plugins/platforms/libqxcb.so")
endforeach()
unset(_driscord_xcb_soname)

file(GLOB_RECURSE _driscord_package_files LIST_DIRECTORIES FALSE
    "${_driscord_package_root}/*")
set(_driscord_elf_files)
foreach(_driscord_candidate IN LISTS _driscord_package_files)
    if(NOT IS_SYMLINK "${_driscord_candidate}")
        execute_process(
            COMMAND "${_driscord_readelf}" -h "${_driscord_candidate}"
            RESULT_VARIABLE _driscord_readelf_result
            OUTPUT_QUIET ERROR_QUIET)
        if(_driscord_readelf_result EQUAL 0)
            list(APPEND _driscord_elf_files "${_driscord_candidate}")
        endif()
    endif()
endforeach()
list(LENGTH _driscord_elf_files _driscord_elf_count)
if(_driscord_elf_count EQUAL 0)
    message(FATAL_ERROR "Runtime component contains no ELF files")
endif()

driscord_run_checked(_driscord_dynamic "readelf -d"
    "${_driscord_readelf}" -d ${_driscord_elf_files})
if(_driscord_dynamic MATCHES
        "(RPATH|RUNPATH)[^\n]*(/opt/qt|/source|/ci/|\\.builds)")
    message(FATAL_ERROR "Build path leaked into packaged RPATH/RUNPATH")
endif()

driscord_run_checked(_driscord_client_dynamic "readelf -d driscord_client"
    "${_driscord_readelf}" -d "${_driscord_executable}")
if(NOT _driscord_client_dynamic MATCHES
        "Library runpath: \\[\\$ORIGIN:\\$ORIGIN/../lib:\\$ORIGIN/cef\\]")
    message(FATAL_ERROR
        "Unexpected RUNPATH for bin/driscord_client: "
        "${_driscord_client_dynamic}")
endif()
foreach(_driscord_forbidden_soname IN ITEMS
        libOpenGL.so.0 libGLX.so.0
        libXcomposite.so.1 libXdamage.so.1 libXfixes.so.3
        libXrandr.so.2 libXtst.so.6)
    if(_driscord_client_dynamic MATCHES
            "Shared library: \\[${_driscord_forbidden_soname}\\]")
        message(FATAL_ERROR
            "bin/driscord_client must not hard-link ${_driscord_forbidden_soname}; "
            "minimal Linux desktops and pure Wayland sessions omit it.")
    endif()
endforeach()
unset(_driscord_forbidden_soname)

driscord_run_checked(_driscord_ldd_output "ldd for packaged ELF files"
    "${_driscord_ldd}" ${_driscord_elf_files})
if(_driscord_ldd_output MATCHES "not found")
    message(FATAL_ERROR "Unresolved dependency in package: ${_driscord_ldd_output}")
endif()
string(REPLACE "${_driscord_package_root}" "<PACKAGE>"
    _driscord_external_ldd_output "${_driscord_ldd_output}")
if(_driscord_external_ldd_output MATCHES
        "(/opt/qt|/source|/ci/|\\.builds)")
    message(FATAL_ERROR "Build-host dependency leaked into package")
endif()

# What the package leaves to the host: sonames every desktop carries, checked
# against the smallest set we support, NixOS appimage-run's FHS environment.
# Anything else ships in lib/ or is linked statically: 0.0.16-0.0.18 took
# GnuTLS, nettle and zstd from the host and did not start where nettle 4 or
# no GnuTLS was installed (Arch, NixOS appimage-run).
set(_driscord_host_libraries ${DRISCORD_LINUX_SYSTEM_LIBRARIES})
set(_driscord_packaged_names)
foreach(_driscord_file IN LISTS _driscord_package_files)
    get_filename_component(_driscord_name "${_driscord_file}" NAME)
    list(APPEND _driscord_packaged_names "${_driscord_name}")
endforeach()
string(REGEX MATCHALL "Shared library: \\[[^]]+\\]" _driscord_needed
    "${_driscord_dynamic}")
list(TRANSFORM _driscord_needed REPLACE "Shared library: \\[([^]]+)\\]" "\\1")
list(REMOVE_DUPLICATES _driscord_needed)
set(_driscord_unexpected_host_libraries)
foreach(_driscord_soname IN LISTS _driscord_needed)
    if(NOT _driscord_soname IN_LIST _driscord_packaged_names
            AND NOT _driscord_soname IN_LIST _driscord_host_libraries)
        list(APPEND _driscord_unexpected_host_libraries "${_driscord_soname}")
    endif()
endforeach()
if(_driscord_unexpected_host_libraries)
    message(FATAL_ERROR
        "Package relies on host libraries outside the allowed set: "
        "${_driscord_unexpected_host_libraries}. Bundle them or, if every "
        "target distribution carries that soname, add it to the list.")
endif()

driscord_run_checked(_driscord_version_info "readelf --version-info"
    "${_driscord_readelf}" --version-info ${_driscord_elf_files})

function(_driscord_max_symbol _prefix _output)
    string(REGEX MATCHALL "${_prefix}_[0-9]+(\\.[0-9]+)+"
        _driscord_symbols "${_driscord_version_info}")
    list(REMOVE_DUPLICATES _driscord_symbols)
    list(SORT _driscord_symbols COMPARE NATURAL ORDER DESCENDING)
    if(_driscord_symbols)
        list(GET _driscord_symbols 0 _driscord_symbol)
    else()
        set(_driscord_symbol "")
    endif()
    set(${_output} "${_driscord_symbol}" PARENT_SCOPE)
endfunction()

_driscord_max_symbol("GLIBC" _driscord_max_glibc)
_driscord_max_symbol("GLIBCXX" _driscord_max_glibcxx)
if(_driscord_max_glibc STREQUAL "" OR _driscord_max_glibcxx STREQUAL "")
    message(FATAL_ERROR "Package has no GLIBC or GLIBCXX symbol requirements")
endif()
string(REPLACE "GLIBC_" "" _driscord_glibc_version "${_driscord_max_glibc}")
string(REPLACE "GLIBCXX_" "" _driscord_glibcxx_version "${_driscord_max_glibcxx}")
if(_driscord_glibc_version VERSION_GREATER "2.34")
    set(_driscord_offenders)
    foreach(_driscord_elf IN LISTS _driscord_elf_files)
        driscord_run_checked(_driscord_file_versions "readelf --version-info"
            "${_driscord_readelf}" --version-info "${_driscord_elf}")
        string(FIND "${_driscord_file_versions}" "${_driscord_max_glibc}" _driscord_position)
        if(NOT _driscord_position EQUAL -1)
            file(RELATIVE_PATH _driscord_relative "${_driscord_package_root}" "${_driscord_elf}")
            driscord_run_checked(_driscord_file_symbols "readelf --dyn-syms"
                "${_driscord_readelf}" --dyn-syms --wide "${_driscord_elf}")
            string(REGEX MATCHALL "[^\n]*${_driscord_max_glibc}[^\n]*"
                _driscord_symbols "${_driscord_file_symbols}")
            list(JOIN _driscord_symbols ", " _driscord_symbol_names)
            list(APPEND _driscord_offenders "${_driscord_relative}: ${_driscord_symbol_names}")
        endif()
    endforeach()
    message(FATAL_ERROR "GLIBC floor exceeded: ${_driscord_max_glibc} > GLIBC_2.34 in ${_driscord_offenders}")
endif()
if(_driscord_glibcxx_version VERSION_GREATER "3.4.30")
    message(FATAL_ERROR
        "GLIBCXX floor exceeded: ${_driscord_max_glibcxx} > GLIBCXX_3.4.30")
endif()

message(STATUS
    "Verified staged Driscord Runtime: ${_driscord_elf_count} ELF files, "
    "${_driscord_max_glibc}, ${_driscord_max_glibcxx}, "
    "${_driscord_version_output}")
