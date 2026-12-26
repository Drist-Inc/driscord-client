driscord_require_client_platform("The pinned Google WebRTC SDK")
set(_driscord_webrtc_platform "${DRISCORD_CLIENT_PLATFORM}")
include("${CMAKE_CURRENT_LIST_DIR}/WebRTCFetch.cmake")

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "Google WebRTC requires a Clang CMake build. Reconfigure this build "
        "with CC=clang CXX=clang++ (or one of the cmake/toolchain files).")
endif()

if(_driscord_webrtc_platform STREQUAL "windows")
    set(_driscord_webrtc_sdk_dir "google-webrtc-sdk-win")
    set(_driscord_webrtc_out_name "driscord-release-win")
    set(_driscord_webrtc_archive_name "webrtc.lib")
elseif(_driscord_webrtc_platform STREQUAL "mac")
    set(_driscord_webrtc_sdk_dir "google-webrtc-sdk-mac")
    set(_driscord_webrtc_out_name "driscord-release-mac")
    set(_driscord_webrtc_archive_name "libwebrtc.a")
elseif(_driscord_webrtc_platform STREQUAL "android")
    set(_driscord_webrtc_sdk_dir "google-webrtc-sdk-android")
    set(_driscord_webrtc_out_name "driscord-release-android")
    set(_driscord_webrtc_archive_name "libwebrtc.a")
else()
    set(_driscord_webrtc_sdk_dir "google-webrtc-sdk")
    set(_driscord_webrtc_out_name "driscord-release")
    set(_driscord_webrtc_archive_name "libwebrtc.a")
endif()

set(_driscord_webrtc_pin_file "${CMAKE_SOURCE_DIR}/third_party/webrtc.json")
if(NOT EXISTS "${_driscord_webrtc_pin_file}")
    message(FATAL_ERROR "WebRTC binary SDK pin is missing: ${_driscord_webrtc_pin_file}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_driscord_webrtc_pin_file}")
file(READ "${_driscord_webrtc_pin_file}" _driscord_webrtc_pin_json)
string(JSON _driscord_expected_revision ERROR_VARIABLE _driscord_rev_json_err GET "${_driscord_webrtc_pin_json}" "revision")
string(JSON _driscord_expected_tarball_sha GET "${_driscord_webrtc_pin_json}"
    "targets" "${_driscord_webrtc_platform}" "sha256")
string(JSON _driscord_expected_archive_sha GET "${_driscord_webrtc_pin_json}"
    "targets" "${_driscord_webrtc_platform}" "archive_sha256")
if(_driscord_webrtc_platform STREQUAL "windows" OR _driscord_webrtc_platform STREQUAL "mac"
   OR _driscord_webrtc_platform STREQUAL "android")
    string(JSON _driscord_expected_builtins_sha GET "${_driscord_webrtc_pin_json}"
        "targets" "${_driscord_webrtc_platform}" "builtins_sha256")
endif()
if(_driscord_webrtc_platform STREQUAL "android")
    string(JSON _driscord_expected_jar_sha GET "${_driscord_webrtc_pin_json}"
        "targets" "${_driscord_webrtc_platform}" "jar_sha256")
endif()
unset(_driscord_webrtc_pin_json)

option(DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK
    "Allow an unpinned local SDK built from Drist-Inc/webrtc when DRISCORD_WEBRTC_SDK_ROOT is set"
    OFF)

if(DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK)
    if("$ENV{DRISCORD_WEBRTC_SDK_ROOT}" STREQUAL "")
        message(FATAL_ERROR
            "DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK=ON requires DRISCORD_WEBRTC_SDK_ROOT to be set explicitly.")
    endif()
    if(NOT EXISTS "$ENV{DRISCORD_WEBRTC_SDK_ROOT}/src/api/peer_connection_interface.h")
        message(FATAL_ERROR
            "DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK=ON: DRISCORD_WEBRTC_SDK_ROOT "
            "($ENV{DRISCORD_WEBRTC_SDK_ROOT}) does not contain src/api/peer_connection_interface.h.")
    endif()
    set(_driscord_webrtc_default_source "$ENV{DRISCORD_WEBRTC_SDK_ROOT}/src")
    set(DRISCORD_WEBRTC_SOURCE_DIR
        "${_driscord_webrtc_default_source}"
        CACHE PATH "Path to the pinned WebRTC binary SDK src directory")
    set(DRISCORD_WEBRTC_OUT_DIR
        "${DRISCORD_WEBRTC_SOURCE_DIR}/out/${_driscord_webrtc_out_name}"
        CACHE PATH "Path to the WebRTC binary SDK out directory")
else()
    if(NOT "$ENV{DRISCORD_WEBRTC_SDK_ROOT}" STREQUAL "")
        if(NOT EXISTS "$ENV{DRISCORD_WEBRTC_SDK_ROOT}/src/api/peer_connection_interface.h")
            message(FATAL_ERROR
                "DRISCORD_WEBRTC_SDK_ROOT ($ENV{DRISCORD_WEBRTC_SDK_ROOT}) "
                "does not contain src/api/peer_connection_interface.h.")
        endif()
        set(_driscord_webrtc_resolved_src "$ENV{DRISCORD_WEBRTC_SDK_ROOT}/src")
        set(DRISCORD_WEBRTC_SOURCE_DIR "${_driscord_webrtc_resolved_src}"
            CACHE PATH "Path to the pinned WebRTC binary SDK src directory" FORCE)
        set(DRISCORD_WEBRTC_OUT_DIR "${DRISCORD_WEBRTC_SOURCE_DIR}/out/${_driscord_webrtc_out_name}"
            CACHE PATH "Path to the WebRTC binary SDK out directory" FORCE)
        unset(_driscord_webrtc_resolved_src)
    else()
        # Always resolve the exact content-addressed SDK directory for the current
        # third_party/webrtc.json tarball pin (fast cache hit; automatically switches
        # when the pin advances even if native archive bytes stayed identical).
        driscord_ensure_webrtc_sdk("${_driscord_webrtc_platform}" _driscord_webrtc_resolved_root)
        set(DRISCORD_WEBRTC_SOURCE_DIR "${_driscord_webrtc_resolved_root}/src"
            CACHE PATH "Path to the pinned WebRTC binary SDK src directory" FORCE)
        set(DRISCORD_WEBRTC_OUT_DIR "${DRISCORD_WEBRTC_SOURCE_DIR}/out/${_driscord_webrtc_out_name}"
            CACHE PATH "Path to the WebRTC binary SDK out directory" FORCE)
        unset(_driscord_webrtc_resolved_root)
    endif()
endif()

if(DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK)
    file(REAL_PATH "$ENV{DRISCORD_WEBRTC_SDK_ROOT}/src" _driscord_custom_src_real)
    file(REAL_PATH "${DRISCORD_WEBRTC_SOURCE_DIR}" _driscord_actual_src_real)
    if(NOT _driscord_actual_src_real STREQUAL _driscord_custom_src_real)
        message(FATAL_ERROR
            "DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK=ON requires DRISCORD_WEBRTC_SOURCE_DIR "
            "(${_driscord_actual_src_real}) to match DRISCORD_WEBRTC_SDK_ROOT/src "
            "(${_driscord_custom_src_real}). Reconfigure with the custom root.")
    endif()
    file(REAL_PATH "${DRISCORD_WEBRTC_SOURCE_DIR}/out/${_driscord_webrtc_out_name}" _driscord_custom_out_real)
    file(REAL_PATH "${DRISCORD_WEBRTC_OUT_DIR}" _driscord_actual_out_real)
    if(NOT _driscord_actual_out_real STREQUAL _driscord_custom_out_real)
        message(FATAL_ERROR
            "DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK=ON requires DRISCORD_WEBRTC_OUT_DIR "
            "(${_driscord_actual_out_real}) to match ${_driscord_custom_out_real}.")
    endif()
    unset(_driscord_custom_src_real)
    unset(_driscord_actual_src_real)
    unset(_driscord_custom_out_real)
    unset(_driscord_actual_out_real)
endif()

set(_driscord_webrtc_archive
    "${DRISCORD_WEBRTC_OUT_DIR}/obj/${_driscord_webrtc_archive_name}")

if(NOT EXISTS "${DRISCORD_WEBRTC_SOURCE_DIR}/api/peer_connection_interface.h")
    message(FATAL_ERROR
        "WebRTC binary SDK headers are missing at ${DRISCORD_WEBRTC_SOURCE_DIR}. "
        "Reconfigure to fetch the pinned SDK from OCI supply or GitHub Release.")
endif()

if(NOT EXISTS "${_driscord_webrtc_archive}")
    message(FATAL_ERROR
        "WebRTC binary SDK archive is missing at ${_driscord_webrtc_archive}. "
        "Reconfigure to fetch the pinned SDK from OCI supply or GitHub Release.")
endif()

find_package(Threads REQUIRED)
if(_driscord_webrtc_platform STREQUAL "linux")
    # The -fuse-ld=lld link option below would otherwise fail only at the
    # first link. The macOS toolchain file already links every try_compile
    # with lld, so a missing ld64.lld fails project() there.
    find_program(_driscord_lld ld.lld REQUIRED)
endif()

set(_driscord_webrtc_include_dirs
    "${DRISCORD_WEBRTC_SOURCE_DIR}"
    "${DRISCORD_WEBRTC_SOURCE_DIR}/third_party/abseil-cpp"
    "${DRISCORD_WEBRTC_SOURCE_DIR}/third_party/libyuv/include"
    "${DRISCORD_WEBRTC_OUT_DIR}/gen")
if(_driscord_webrtc_platform STREQUAL "android")
    list(APPEND _driscord_webrtc_include_dirs
        "${DRISCORD_WEBRTC_OUT_DIR}/gen/jni_headers")
endif()

set(_driscord_boringssl_include
    "${DRISCORD_WEBRTC_SOURCE_DIR}/third_party/boringssl/src/include")
if(NOT EXISTS "${_driscord_boringssl_include}/openssl/curve25519.h")
    message(FATAL_ERROR
        "BoringSSL headers are missing at ${_driscord_boringssl_include}. "
        "Reconfigure to re-fetch the pinned WebRTC binary SDK.")
endif()
add_library(driscord_boringssl_headers INTERFACE IMPORTED GLOBAL)
add_library(driscord::boringssl_headers ALIAS driscord_boringssl_headers)
set_target_properties(driscord_boringssl_headers PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${_driscord_boringssl_include}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_driscord_boringssl_include}")
unset(_driscord_boringssl_include)

add_library(driscord_google_webrtc STATIC IMPORTED GLOBAL)
add_library(driscord::google_webrtc ALIAS driscord_google_webrtc)
set_target_properties(driscord_google_webrtc PROPERTIES
    IMPORTED_LOCATION "${_driscord_webrtc_archive}"
    INTERFACE_INCLUDE_DIRECTORIES
        "${_driscord_webrtc_include_dirs}"
    INTERFACE_SYSTEM_INCLUDE_DIRECTORIES
        "${_driscord_webrtc_include_dirs}"
)

set(_driscord_sdk_checksums "${DRISCORD_WEBRTC_OUT_DIR}/driscord-sdk.sha256")
if(NOT EXISTS "${_driscord_sdk_checksums}")
    message(FATAL_ERROR "WebRTC binary SDK has no archive checksum manifest; reconfigure to re-fetch the pinned SDK.")
endif()
file(STRINGS "${_driscord_sdk_checksums}" _driscord_sdk_records)
file(SHA256 "${_driscord_webrtc_archive}" _driscord_archive_hash)
list(FIND _driscord_sdk_records "${_driscord_archive_hash}  ${_driscord_webrtc_archive_name}" _driscord_archive_record)
if(_driscord_archive_record EQUAL -1)
    message(FATAL_ERROR "WebRTC binary SDK archive is corrupt; reconfigure to re-fetch the pinned SDK.")
endif()
if(NOT DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK AND NOT _driscord_archive_hash STREQUAL _driscord_expected_archive_sha)
    message(FATAL_ERROR
        "WebRTC binary SDK archive mismatch for ${_driscord_webrtc_platform}: "
        "expected ${_driscord_expected_archive_sha}, got ${_driscord_archive_hash}. "
        "Reconfigure with the pinned SDK (or unset DRISCORD_WEBRTC_SDK_ROOT).")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_driscord_sdk_checksums}" "${_driscord_webrtc_archive}" "${DRISCORD_WEBRTC_OUT_DIR}/args.gn")
if(NOT DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK AND NOT _driscord_rev_json_err AND NOT _driscord_expected_revision STREQUAL "")
    set(_driscord_sdk_revision_file "${DRISCORD_WEBRTC_OUT_DIR}/driscord-sdk-revision")
    if(NOT EXISTS "${_driscord_sdk_revision_file}")
        message(FATAL_ERROR "WebRTC binary SDK is missing driscord-sdk-revision; reconfigure to re-fetch the pinned SDK.")
    endif()
    file(READ "${_driscord_sdk_revision_file}" _driscord_actual_revision)
    string(STRIP "${_driscord_actual_revision}" _driscord_actual_revision)
    if(NOT _driscord_actual_revision STREQUAL _driscord_expected_revision)
        message(FATAL_ERROR
            "WebRTC binary SDK revision mismatch: expected ${_driscord_expected_revision}, got ${_driscord_actual_revision}. "
            "Reconfigure with the pinned SDK (or unset DRISCORD_WEBRTC_SDK_ROOT).")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_driscord_sdk_revision_file}")
    unset(_driscord_sdk_revision_file)
    unset(_driscord_actual_revision)
endif()
unset(_driscord_rev_json_err)
unset(_driscord_expected_revision)

if(_driscord_webrtc_platform STREQUAL "windows")
    set(_driscord_webrtc_builtins
        "${DRISCORD_WEBRTC_OUT_DIR}/obj/clang_rt.builtins-x86_64.lib")
    if(NOT EXISTS "${_driscord_webrtc_builtins}")
        message(FATAL_ERROR
            "clang_rt.builtins-x86_64.lib is missing next to the WebRTC archive. "
            "Reconfigure to re-fetch the pinned Windows WebRTC SDK.")
    endif()
    file(SHA256 "${_driscord_webrtc_builtins}" _driscord_builtins_hash)
    list(FIND _driscord_sdk_records "${_driscord_builtins_hash}  clang_rt.builtins-x86_64.lib" _driscord_builtins_record)
    if(_driscord_builtins_record EQUAL -1
       OR (NOT DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK AND NOT _driscord_builtins_hash STREQUAL _driscord_expected_builtins_sha))
        message(FATAL_ERROR "Windows WebRTC SDK builtins checksum mismatch; reconfigure to re-fetch the pinned SDK.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_driscord_webrtc_builtins}")
    set_target_properties(driscord_google_webrtc PROPERTIES
        INTERFACE_COMPILE_DEFINITIONS
            "WEBRTC_WIN;NOMINMAX;WIN32_LEAN_AND_MEAN"
        # rtc_base's socket server needs WinSock (ws2_32): a target that links
        # WebRTC without libdatachannel or Qt Network, like the microphone
        # test, gets it from nowhere else.
        INTERFACE_LINK_LIBRARIES
            "Threads::Threads;${_driscord_webrtc_builtins};crypt32;iphlpapi;secur32;winmm;ws2_32;ole32;oleaut32;strmiids;user32;dmoguids;wmcodecdspuuid;amstrmid;msdmo;d3d11;dxgi;shcore;dwmapi;avrt"
        INTERFACE_LINK_OPTIONS "/NODEFAULTLIB:Avrt.lib"
    )
    unset(_driscord_webrtc_builtins)
elseif(_driscord_webrtc_platform STREQUAL "mac")
    # The archive is built by Chromium's clang, whose darwin compiler-rt is not
    # part of a distribution LLVM package; the SDK export carries it along.
    set(_driscord_webrtc_builtins
        "${DRISCORD_WEBRTC_OUT_DIR}/obj/libclang_rt.osx.a")
    if(NOT EXISTS "${_driscord_webrtc_builtins}")
        message(FATAL_ERROR
            "libclang_rt.osx.a is missing next to the WebRTC archive. "
            "Reconfigure to re-fetch the pinned macOS WebRTC SDK.")
    endif()
    file(SHA256 "${_driscord_webrtc_builtins}" _driscord_builtins_hash)
    list(FIND _driscord_sdk_records "${_driscord_builtins_hash}  libclang_rt.osx.a" _driscord_builtins_record)
    if(_driscord_builtins_record EQUAL -1
       OR (NOT DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK AND NOT _driscord_builtins_hash STREQUAL _driscord_expected_builtins_sha))
        message(FATAL_ERROR "macOS WebRTC SDK builtins checksum mismatch; reconfigure to re-fetch the pinned SDK.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_driscord_webrtc_builtins}")
    # The framework set mirrors `gn desc //:webrtc frameworks`; ScreenCaptureKit
    # is weak there because WebRTC resolves it at runtime behind @available.
    set_target_properties(driscord_google_webrtc PROPERTIES
        INTERFACE_COMPILE_DEFINITIONS
            "WEBRTC_MAC;WEBRTC_POSIX"
        INTERFACE_LINK_LIBRARIES
            "Threads::Threads;${_driscord_webrtc_builtins};-framework AppKit;-framework ApplicationServices;-framework AudioToolbox;-framework AVFoundation;-framework CoreAudio;-framework CoreGraphics;-framework CoreMedia;-framework CoreVideo;-framework Foundation;-framework IOKit;-framework IOSurface;-weak_framework ScreenCaptureKit"
    )
    unset(_driscord_webrtc_builtins)
elseif(_driscord_webrtc_platform STREQUAL "android")
    set(DRISCORD_WEBRTC_ANDROID_JAR "${DRISCORD_WEBRTC_OUT_DIR}/libwebrtc.jar")
    set(_driscord_webrtc_builtins
        "${DRISCORD_WEBRTC_OUT_DIR}/obj/libclang_rt.builtins-aarch64-android.a")
    if(NOT EXISTS "${_driscord_webrtc_builtins}")
        message(FATAL_ERROR "Android WebRTC SDK is missing the matching Clang builtins archive. Rebuild the SDK.")
    endif()
    file(SHA256 "${_driscord_webrtc_builtins}" _driscord_builtins_hash)
    list(FIND _driscord_sdk_records "${_driscord_builtins_hash}  libclang_rt.builtins-aarch64-android.a" _driscord_builtins_record)
    if(_driscord_builtins_record EQUAL -1
       OR (NOT DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK AND NOT _driscord_builtins_hash STREQUAL _driscord_expected_builtins_sha))
        message(FATAL_ERROR "Android WebRTC Clang builtins archive mismatch; reconfigure to re-fetch the pinned SDK.")
    endif()
    if(NOT EXISTS "${DRISCORD_WEBRTC_ANDROID_JAR}")
        message(FATAL_ERROR "Android WebRTC SDK is missing libwebrtc.jar. Reconfigure to re-fetch the pinned SDK.")
    endif()
    file(SHA256 "${DRISCORD_WEBRTC_ANDROID_JAR}" _driscord_jar_hash)
    list(FIND _driscord_sdk_records "${_driscord_jar_hash}  libwebrtc.jar" _driscord_jar_record)
    if(_driscord_jar_record EQUAL -1
       OR (NOT DRISCORD_WEBRTC_ALLOW_CUSTOM_SDK AND NOT _driscord_jar_hash STREQUAL _driscord_expected_jar_sha))
        message(FATAL_ERROR "Android WebRTC Java archive mismatch; reconfigure to re-fetch the pinned SDK.")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${_driscord_webrtc_builtins}" "${DRISCORD_WEBRTC_ANDROID_JAR}")
    driscord_verify_webrtc_android_jar("${DRISCORD_WEBRTC_ANDROID_JAR}" _driscord_jar_ok _driscord_jar_err)
    if(NOT _driscord_jar_ok)
        message(FATAL_ERROR "Android WebRTC Java archive validation failed: ${_driscord_jar_err}")
    endif()
    unset(_driscord_jar_ok)
    unset(_driscord_jar_err)
    set_target_properties(driscord_google_webrtc PROPERTIES
        INTERFACE_COMPILE_DEFINITIONS "WEBRTC_ANDROID;WEBRTC_LINUX;WEBRTC_POSIX"
        INTERFACE_LINK_LIBRARIES "Threads::Threads;${_driscord_webrtc_builtins};android;log;OpenSLES;EGL;GLESv2;${CMAKE_DL_LIBS}")
    unset(_driscord_webrtc_builtins)
else()
    set(_driscord_webrtc_definitions "WEBRTC_LINUX;WEBRTC_POSIX")
    set(_driscord_webrtc_libraries "Threads::Threads;${CMAKE_DL_LIBS}")
    set(_driscord_webrtc_has_x11 FALSE)
    set(_driscord_webrtc_has_pipewire FALSE)
    if(EXISTS "${DRISCORD_WEBRTC_OUT_DIR}/args.gn")
        file(STRINGS "${DRISCORD_WEBRTC_OUT_DIR}/args.gn"
            _driscord_webrtc_x11_arg
            REGEX "^[ \t]*rtc_use_x11[ \t]*=[ \t]*true[ \t]*(#.*)?$")
        if(_driscord_webrtc_x11_arg)
            set(_driscord_webrtc_has_x11 TRUE)
        endif()
        file(STRINGS "${DRISCORD_WEBRTC_OUT_DIR}/args.gn"
            _driscord_webrtc_pipewire_arg
            REGEX "^[ \t]*rtc_use_pipewire[ \t]*=[ \t]*true[ \t]*(#.*)?$")
        if(_driscord_webrtc_pipewire_arg)
            set(_driscord_webrtc_has_pipewire TRUE)
        endif()
        unset(_driscord_webrtc_x11_arg)
        unset(_driscord_webrtc_pipewire_arg)
    endif()
    if(_driscord_webrtc_has_x11)
        find_package(X11 REQUIRED)
        # Resolve legacy X11 extension symbols in the WebRTC archive lazily via
        # dlopen so the binary starts cleanly on pure Wayland systems without
        # libXcomposite/Xdamage/Xfixes/Xrandr/Xtst.
        add_library(driscord_google_webrtc_x11_dlopen STATIC "${CMAKE_SOURCE_DIR}/third_party/webrtc/google_webrtc_x11_dlopen.c")
        set_target_properties(driscord_google_webrtc_x11_dlopen PROPERTIES POSITION_INDEPENDENT_CODE ON)
        target_include_directories(driscord_google_webrtc_x11_dlopen PRIVATE ${X11_INCLUDE_DIR})
        target_compile_options(driscord_google_webrtc_x11_dlopen PRIVATE -Wall -Wextra -Wpedantic)
        list(APPEND _driscord_webrtc_definitions WEBRTC_USE_X11)
        list(APPEND _driscord_webrtc_libraries X11::X11 ${X11_Xext_LIB} driscord_google_webrtc_x11_dlopen)
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DRISCORD_LINUX_DRM REQUIRED IMPORTED_TARGET gbm libdrm)
    list(APPEND _driscord_webrtc_libraries PkgConfig::DRISCORD_LINUX_DRM)
    if(_driscord_webrtc_has_pipewire)
        pkg_check_modules(DRISCORD_WEBRTC_PORTAL REQUIRED IMPORTED_TARGET gio-2.0 gio-unix-2.0)
        list(APPEND _driscord_webrtc_definitions WEBRTC_USE_PIPEWIRE WEBRTC_USE_GIO)
        list(APPEND _driscord_webrtc_libraries PkgConfig::DRISCORD_WEBRTC_PORTAL)
    endif()
    add_library(driscord_google_webrtc_glibc STATIC "${CMAKE_SOURCE_DIR}/third_party/webrtc/google_webrtc_glibc.c")
    set_target_properties(driscord_google_webrtc_glibc PROPERTIES POSITION_INDEPENDENT_CODE ON)
    list(APPEND _driscord_webrtc_libraries driscord_google_webrtc_glibc)
    set_target_properties(driscord_google_webrtc PROPERTIES
        INTERFACE_COMPILE_DEFINITIONS "${_driscord_webrtc_definitions}"
        INTERFACE_LINK_LIBRARIES "${_driscord_webrtc_libraries}"
        INTERFACE_LINK_OPTIONS "-fuse-ld=lld;-Wl,--wrap=hypot;-Wl,--wrap=hypotf"
    )
    unset(_driscord_webrtc_has_x11)
    unset(_driscord_webrtc_has_pipewire)
    unset(_driscord_webrtc_definitions)
    unset(_driscord_webrtc_libraries)
endif()

set_property(TARGET driscord_google_webrtc APPEND PROPERTY
    INTERFACE_COMPILE_DEFINITIONS DRISCORD_WEBRTC_OPUS_DRED)

unset(_driscord_webrtc_archive)
unset(_driscord_webrtc_archive_name)
unset(_driscord_webrtc_cache)
unset(_driscord_webrtc_cached_source)
unset(_driscord_webrtc_default_source)
unset(_driscord_webrtc_out_name)
unset(_driscord_webrtc_platform)
unset(_driscord_webrtc_sdk_dir)
