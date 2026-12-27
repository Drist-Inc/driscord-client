include("${CMAKE_CURRENT_LIST_DIR}/VerifyPackageCommon.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../deps/WindowsSystemDlls.cmake")

driscord_require_variables("pre-build script" CPACK_TEMPORARY_INSTALL_DIRECTORY)
driscord_find_staged_file(_driscord_executable
    "${CPACK_TEMPORARY_INSTALL_DIRECTORY}" driscord_client.exe
    driscord_client.exe)
get_filename_component(_driscord_package_root "${_driscord_executable}" DIRECTORY)
driscord_require_paths("${_driscord_package_root}" ""
    qt.conf
    driscord_codec_probe.exe
    proxy/sing-box.exe
    proxy/LICENSE
    driscord_client.dll
    driscord_cef_helper.exe
    driscord_cef_helper.dll
    libcef.dll
    chrome_elf.dll
    icudtl.dat
    v8_context_snapshot.bin
    resources.pak
    chrome_100_percent.pak
    chrome_200_percent.pak
    locales/en-US.pak
    CEF-LICENSE.txt
    Qt6Core.dll
    Qt6Gui.dll
    Qt6Quick.dll
    Qt6WebSockets.dll
    msvcp140.dll
    vcruntime140.dll
    vcruntime140_1.dll
    avcodec-61.dll
    avutil-59.dll
    swresample-5.dll
    plugins/platforms/qwindows.dll
    plugins/styles/qmodernwindowsstyle.dll
    plugins/multimedia/ffmpegmediaplugin.dll
    plugins/tls/qschannelbackend.dll
    plugins/iconengines/qsvgicon.dll
    plugins/imageformats/qgif.dll
    plugins/imageformats/qjpeg.dll
    qml/QtQuick/qmldir
    qml/QtQuick/Controls/qmldir
    qml/QtQuick/Effects/qmldir)

driscord_qt_forbidden_paths(WINDOWS _driscord_forbidden_paths)
driscord_forbid_paths("${_driscord_package_root}" ""
    ${_driscord_forbidden_paths})
driscord_forbid_leftovers("${_driscord_package_root}" "\\.pdb$" "Debug files")

find_program(_driscord_objdump NAMES llvm-objdump objdump REQUIRED)

file(GLOB_RECURSE _driscord_package_files LIST_DIRECTORIES FALSE
    "${_driscord_package_root}/*.dll" "${_driscord_package_root}/*.exe")

set(_driscord_shipped_names "")
foreach(_driscord_packaged_file IN LISTS _driscord_package_files)
    get_filename_component(_driscord_name "${_driscord_packaged_file}" NAME)
    string(TOLOWER "${_driscord_name}" _driscord_name)
    list(APPEND _driscord_shipped_names "${_driscord_name}")
endforeach()

set(_driscord_pe_count 0)
foreach(_driscord_packaged_file IN LISTS _driscord_package_files)
    driscord_run_checked(_driscord_objdump_output
        "objdump for ${_driscord_packaged_file}"
        "${_driscord_objdump}" -p "${_driscord_packaged_file}")
    math(EXPR _driscord_pe_count "${_driscord_pe_count} + 1")
    string(REGEX MATCHALL "DLL Name: [^\n]+" _driscord_imports
        "${_driscord_objdump_output}")
    foreach(_driscord_import IN LISTS _driscord_imports)
        string(REGEX REPLACE "^DLL Name: *" "" _driscord_import
            "${_driscord_import}")
        string(STRIP "${_driscord_import}" _driscord_import)
        string(TOLOWER "${_driscord_import}" _driscord_import)
        if(NOT _driscord_import IN_LIST _driscord_shipped_names
                AND NOT _driscord_import MATCHES
                    "${DRISCORD_WINDOWS_SYSTEM_DLL_REGEX}")
            message(FATAL_ERROR
                "${_driscord_packaged_file} imports ${_driscord_import}, "
                "which is neither packaged nor an operating-system DLL")
        endif()
    endforeach()
endforeach()
if(_driscord_pe_count EQUAL 0)
    message(FATAL_ERROR "Runtime component contains no PE files")
endif()

message(STATUS
    "Verified staged Driscord Windows Runtime: ${_driscord_pe_count} PE "
    "files, imports closed over the package and the OS allowlist")
