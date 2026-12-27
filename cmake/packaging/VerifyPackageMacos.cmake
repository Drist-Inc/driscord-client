include("${CMAKE_CURRENT_LIST_DIR}/VerifyPackageCommon.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/MachO.cmake")

driscord_require_variables("pre-build script"
    CPACK_TEMPORARY_INSTALL_DIRECTORY CPACK_DRISCORD_LIPO CPACK_DRISCORD_OTOOL
    CPACK_DRISCORD_PYTHON3 CPACK_DRISCORD_MAC_BUNDLE CPACK_DRISCORD_CEF_ROOT)
set(_driscord_bundle_name "${CPACK_DRISCORD_MAC_BUNDLE}")
driscord_find_staged_file(_driscord_executable
    "${CPACK_TEMPORARY_INSTALL_DIRECTORY}"
    "${_driscord_bundle_name}/Contents/MacOS/driscord_client" "${_driscord_bundle_name}")
get_filename_component(_driscord_contents "${_driscord_executable}" DIRECTORY)
get_filename_component(_driscord_contents "${_driscord_contents}" DIRECTORY)
get_filename_component(_driscord_bundle "${_driscord_contents}" DIRECTORY)
get_filename_component(_driscord_package_root "${_driscord_bundle}" DIRECTORY)
get_filename_component(_driscord_app_name "${_driscord_bundle}" NAME_WE)
driscord_require_paths("${_driscord_contents}" "${_driscord_bundle_name}/Contents/"
    "Frameworks/Chromium Embedded Framework.framework/Chromium Embedded Framework"
    "Frameworks/Chromium Embedded Framework.framework/Resources/icudtl.dat"
    MacOS/driscord_codec_probe
    MacOS/proxy/sing-box
    MacOS/proxy/LICENSE
    Resources/CEF-LICENSE.txt)
foreach(_driscord_suffix IN ITEMS "" " (Alerts)" " (GPU)" " (Plugin)" " (Renderer)")
    driscord_require_paths("${_driscord_contents}" "${_driscord_bundle_name}/Contents/"
        "Frameworks/${_driscord_app_name} Helper${_driscord_suffix}.app/Contents/Info.plist"
        "Frameworks/${_driscord_app_name} Helper${_driscord_suffix}.app/Contents/MacOS/${_driscord_app_name} Helper${_driscord_suffix}")
endforeach()

# Inspect only our executables: third-party frameworks keep their signed bytes.
driscord_macho_require_stripped("${CPACK_DRISCORD_OTOOL}" "${_driscord_executable}")
driscord_macho_require_stripped("${CPACK_DRISCORD_OTOOL}" "${_driscord_contents}/MacOS/driscord_codec_probe")
foreach(_driscord_suffix IN ITEMS "" " (Alerts)" " (GPU)" " (Plugin)" " (Renderer)")
    driscord_macho_require_stripped("${CPACK_DRISCORD_OTOOL}"
        "${_driscord_contents}/Frameworks/${_driscord_app_name} Helper${_driscord_suffix}.app/Contents/MacOS/${_driscord_app_name} Helper${_driscord_suffix}")
endforeach()

# The archive is unpacked straight into /Applications or wherever the user
# keeps apps, and the updater moves each top-level entry into place: anything
# beside the bundle would land there too.
file(GLOB _driscord_top_level "${_driscord_package_root}/*")
if(NOT _driscord_top_level STREQUAL _driscord_bundle)
    message(FATAL_ERROR
        "The package root must hold ${_driscord_bundle_name} alone, found: "
        "${_driscord_top_level}")
endif()

driscord_require_paths("${_driscord_contents}" "${_driscord_bundle_name}/Contents/"
    Info.plist
    PkgInfo
    Resources/qt.conf
    Resources/driscord.icns
    Frameworks/QtCore.framework/Versions/A/QtCore
    Frameworks/QtCore.framework/Versions/A/Resources/Info.plist
    Frameworks/QtGui.framework/Versions/A/QtGui
    Frameworks/QtQuick.framework/Versions/A/QtQuick
    Frameworks/QtMultimedia.framework/Versions/A/QtMultimedia
    Frameworks/QtWebSockets.framework/Versions/A/QtWebSockets
    "Frameworks/Chromium Embedded Framework.framework/Resources/Info.plist"
    "Frameworks/Chromium Embedded Framework.framework/Resources/resources.pak"
    "Frameworks/Chromium Embedded Framework.framework/Resources/chrome_100_percent.pak"
    "Frameworks/Chromium Embedded Framework.framework/Resources/chrome_200_percent.pak"
    "Frameworks/Chromium Embedded Framework.framework/Resources/en.lproj/locale.pak"
    Frameworks/libavcodec.61.dylib
    Frameworks/libavutil.59.dylib
    Frameworks/libswresample.5.dylib
    PlugIns/platforms/libqcocoa.dylib
    PlugIns/styles/libqmacstyle.dylib
    PlugIns/tls/libqsecuretransportbackend.dylib
    PlugIns/iconengines/libqsvgicon.dylib
    PlugIns/multimedia/libffmpegmediaplugin.dylib
    PlugIns/imageformats/libqgif.dylib
    PlugIns/imageformats/libqjpeg.dylib
    Resources/qml/QtQuick/qmldir
    Resources/qml/QtQuick/Controls/qmldir
    Resources/qml/QtQuick/Controls/Basic/qmldir
    Resources/qml/QtQuick/Effects/qmldir)

driscord_require_paths("${_driscord_contents}" "${_driscord_bundle_name}/Contents/"
    "Frameworks/Chromium Embedded Framework.framework/Resources/v8_context_snapshot.arm64.bin")

file(READ "${_driscord_contents}/Info.plist" _driscord_info_plist)
if(NOT _driscord_info_plist MATCHES
        "<key>NSPrincipalClass</key>[ \t\r\n]*<string>DriscordCefApplication</string>")
    message(FATAL_ERROR "CEF requires NSPrincipalClass=DriscordCefApplication")
endif()
foreach(_driscord_plist_key IN ITEMS
        CFBundleExecutable NSMicrophoneUsageDescription NSCameraUsageDescription
        NSScreenCaptureUsageDescription)
    if(NOT _driscord_info_plist MATCHES "<key>${_driscord_plist_key}</key>")
        message(FATAL_ERROR "Info.plist lacks ${_driscord_plist_key}")
    endif()
endforeach()

driscord_qt_forbidden_paths(MACOS _driscord_forbidden_paths)
driscord_forbid_paths("${_driscord_contents}" "${_driscord_bundle_name}/Contents/"
    ${_driscord_forbidden_paths})

# Signed Qt frameworks seal their headers and PRL files as required resources.
# The resource check permits only sealed copies; other development files stay out.
set(_driscord_cef_resource_args)
list(APPEND _driscord_cef_resource_args --cef-framework
    "${CPACK_DRISCORD_CEF_ROOT}/Release/Chromium Embedded Framework.framework")
driscord_run_checked(_driscord_resource_check "macOS framework resource verification"
    "${CPACK_DRISCORD_PYTHON3}"
    "${CMAKE_CURRENT_LIST_DIR}/../../scripts/verify_macos_resources.py"
    "${_driscord_contents}/Frameworks" ${_driscord_cef_resource_args})
string(STRIP "${_driscord_resource_check}" _driscord_resource_check)
message(STATUS "${_driscord_resource_check}")
driscord_forbid_leftovers("${_driscord_contents}" "\\.dSYM$" "Development files")
file(GLOB_RECURSE _driscord_dev_files LIST_DIRECTORIES TRUE
    "${_driscord_contents}/*")
list(FILTER _driscord_dev_files INCLUDE REGEX "(/Headers|\\.prl)$")
foreach(_driscord_dev_file IN LISTS _driscord_dev_files)
    file(RELATIVE_PATH _driscord_relative "${_driscord_contents}"
        "${_driscord_dev_file}")
    if(NOT _driscord_relative MATCHES "^Frameworks/[^/]+\\.framework/")
        message(FATAL_ERROR "Development files leaked into the package: ${_driscord_relative}")
    endif()
endforeach()

# Every Mach-O must be a thin arm64 image, and every @rpath reference must
# resolve inside Contents/Frameworks -- the only run path the bundle has.
file(GLOB_RECURSE _driscord_macho LIST_DIRECTORIES FALSE
    "${_driscord_contents}/PlugIns/*.dylib"
    "${_driscord_contents}/Resources/qml/*.dylib"
    "${_driscord_contents}/Frameworks/*.dylib"
    "${_driscord_contents}/Frameworks/*.framework/Versions/A/*")
list(FILTER _driscord_macho EXCLUDE REGEX "/Versions/A/(Headers|Resources|_CodeSignature|Helpers)/")
file(GLOB_RECURSE _driscord_cef_helpers LIST_DIRECTORIES FALSE
    "${_driscord_contents}/Frameworks/Driscord Helper*.app/Contents/MacOS/*")
list(APPEND _driscord_macho ${_driscord_cef_helpers})
list(APPEND _driscord_macho "${_driscord_executable}" "${_driscord_contents}/MacOS/driscord_codec_probe" "${_driscord_contents}/MacOS/proxy/sing-box")
list(APPEND _driscord_macho
    "${_driscord_contents}/Frameworks/Chromium Embedded Framework.framework/Chromium Embedded Framework")
foreach(_driscord_suffix IN ITEMS "" " (Alerts)" " (GPU)" " (Plugin)" " (Renderer)")
    list(APPEND _driscord_macho
        "${_driscord_contents}/Frameworks/${_driscord_app_name} Helper${_driscord_suffix}.app/Contents/MacOS/${_driscord_app_name} Helper${_driscord_suffix}")
endforeach()
set(_driscord_macho_count 0)
foreach(_driscord_binary IN LISTS _driscord_macho)
    if(IS_SYMLINK "${_driscord_binary}")
        continue()
    endif()
    driscord_macho_archs("${CPACK_DRISCORD_LIPO}" "${_driscord_binary}"
        _driscord_archs)
    if(NOT _driscord_archs STREQUAL "arm64")
        message(FATAL_ERROR
            "${_driscord_binary} is not a thin arm64 Mach-O "
            "(lipo: '${_driscord_archs}')")
    endif()
    driscord_macho_references("${CPACK_DRISCORD_OTOOL}" "${_driscord_binary}"
        _driscord_references)
    foreach(_driscord_reference IN LISTS _driscord_references)
        if(_driscord_reference MATCHES "${DRISCORD_MACHO_SYSTEM_REGEX}")
            continue()
        endif()
        if(_driscord_reference MATCHES "^@rpath/(.+)$")
            set(_driscord_resolved "${_driscord_contents}/Frameworks/${CMAKE_MATCH_1}")
        elseif(_driscord_reference MATCHES "^@loader_path/(.+)$")
            get_filename_component(_driscord_loader_dir "${_driscord_binary}"
                DIRECTORY)
            set(_driscord_resolved "${_driscord_loader_dir}/${CMAKE_MATCH_1}")
        else()
            set(_driscord_resolved "")
        endif()
        if(_driscord_resolved STREQUAL "" OR NOT EXISTS "${_driscord_resolved}")
            message(FATAL_ERROR
                "${_driscord_binary} loads ${_driscord_reference}, which the "
                "bundle does not provide")
        endif()
    endforeach()
    math(EXPR _driscord_macho_count "${_driscord_macho_count} + 1")
endforeach()

message(STATUS
    "Verified staged ${_driscord_bundle_name}: ${_driscord_macho_count} thin arm64 Mach-O "
    "images, load commands closed over Contents/Frameworks and the OS")
