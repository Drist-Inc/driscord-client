include_guard(GLOBAL)

if(ANDROID OR IOS OR NOT (WIN32 OR APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "The CEF activity prototype supports desktop Windows, Linux and macOS only")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/CEFFetch.cmake")
if(WIN32)
    set(_driscord_cef_target "windows")
elseif(APPLE)
    set(_driscord_cef_target "mac")
else()
    set(_driscord_cef_target "linux")
endif()

set(_driscord_cef_pin_file "${CMAKE_SOURCE_DIR}/third_party/cef.json")
if(NOT EXISTS "${_driscord_cef_pin_file}")
    message(FATAL_ERROR "CEF binary SDK pin is missing: ${_driscord_cef_pin_file}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_driscord_cef_pin_file}")
file(READ "${_driscord_cef_pin_file}" _driscord_cef_pin_json)
string(JSON _driscord_cef_expected_version GET "${_driscord_cef_pin_json}" "version")
string(JSON _driscord_cef_expected_commit GET "${_driscord_cef_pin_json}" "commit")
string(JSON _driscord_cef_expected_sha GET "${_driscord_cef_pin_json}" "targets" "${_driscord_cef_target}" "sha256")

set(_driscord_cef_known_cache "${CMAKE_SOURCE_DIR}/.cache/cef-sdk")
if(NOT "$ENV{DRISCORD_CEF_SDK_CACHE}" STREQUAL "")
    set(_driscord_cef_known_cache "$ENV{DRISCORD_CEF_SDK_CACHE}")
endif()
get_filename_component(_driscord_cef_known_cache "${_driscord_cef_known_cache}" ABSOLUTE)

set(_driscord_cef_is_legacy_cache FALSE)
if(DEFINED DRISCORD_CEF_ROOT AND NOT DRISCORD_CEF_ROOT STREQUAL "")
    get_filename_component(_driscord_cef_root_abs "${DRISCORD_CEF_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
    get_filename_component(_driscord_cef_root_parent "${_driscord_cef_root_abs}" DIRECTORY)
    get_filename_component(_driscord_cef_root_leaf "${_driscord_cef_root_abs}" NAME)
    if(_driscord_cef_root_parent STREQUAL _driscord_cef_known_cache
       AND _driscord_cef_root_leaf MATCHES "^(linux|windows|mac)-([a-f0-9]+)$")
        string(LENGTH "${CMAKE_MATCH_2}" _driscord_cef_leaf_len)
        if(_driscord_cef_leaf_len EQUAL 64)
            set(_driscord_cef_is_legacy_cache TRUE)
        endif()
        unset(_driscord_cef_leaf_len)
    endif()
    unset(_driscord_cef_root_abs)
    unset(_driscord_cef_root_parent)
    unset(_driscord_cef_root_leaf)
endif()
unset(_driscord_cef_known_cache)

# Precedence:
# 1. Explicit caller -DDRISCORD_CEF_ROOT=... (not previously auto-managed, env-seeded, or legacy cache).
# 2. Explicit DRISCORD_CEF_ROOT environment variable.
# 3. Automatic content-addressed resolution via CEFFetch.cmake.
if(DEFINED DRISCORD_CEF_ROOT AND NOT DRISCORD_CEF_ROOT STREQUAL ""
   AND NOT DRISCORD_CEF_ROOT STREQUAL _DRISCORD_CEF_MANAGED_ROOT
   AND NOT DRISCORD_CEF_ROOT STREQUAL _DRISCORD_CEF_ENV_ROOT
   AND NOT _driscord_cef_is_legacy_cache)
    set(DRISCORD_CEF_ROOT "${DRISCORD_CEF_ROOT}" CACHE PATH
        "Extracted CEF binary SDK for the target platform")
    set(_DRISCORD_CEF_MANAGED_ROOT "" CACHE INTERNAL "")
    set(_DRISCORD_CEF_ENV_ROOT "" CACHE INTERNAL "")
elseif(NOT "$ENV{DRISCORD_CEF_ROOT}" STREQUAL "")
    set(DRISCORD_CEF_ROOT "$ENV{DRISCORD_CEF_ROOT}" CACHE PATH
        "Extracted CEF binary SDK for the target platform" FORCE)
    set(_DRISCORD_CEF_MANAGED_ROOT "" CACHE INTERNAL "")
    set(_DRISCORD_CEF_ENV_ROOT "$ENV{DRISCORD_CEF_ROOT}" CACHE INTERNAL "")
else()
    driscord_ensure_cef_sdk("${_driscord_cef_target}" _driscord_cef_resolved_root)
    set(DRISCORD_CEF_ROOT "${_driscord_cef_resolved_root}" CACHE PATH
        "Extracted CEF binary SDK for the target platform" FORCE)
    set(_DRISCORD_CEF_MANAGED_ROOT "${_driscord_cef_resolved_root}" CACHE INTERNAL "")
    set(_DRISCORD_CEF_ENV_ROOT "" CACHE INTERNAL "")
    unset(_driscord_cef_resolved_root)
endif()
unset(_driscord_cef_is_legacy_cache)
unset(_driscord_cef_expected_sha)
if(NOT IS_DIRECTORY "${DRISCORD_CEF_ROOT}")
    message(FATAL_ERROR "DRISCORD_CEF_ROOT (${DRISCORD_CEF_ROOT}) does not exist for CEF ${_driscord_cef_expected_version}")
endif()
get_filename_component(CEF_ROOT "${DRISCORD_CEF_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
driscord_verify_cef_sdk("${CEF_ROOT}" "${_driscord_cef_target}" "${_driscord_cef_pin_json}"
    _driscord_cef_verify_ok _driscord_cef_verify_err)
if(NOT _driscord_cef_verify_ok)
    message(FATAL_ERROR "DRISCORD_CEF_ROOT verification failed: ${_driscord_cef_verify_err}")
endif()
_driscord_cef_target_library("${_driscord_cef_target}" _driscord_cef_library_rel)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CEF_ROOT}/include/cef_version.h" "${CEF_ROOT}/Release/${_driscord_cef_library_rel}")
unset(_driscord_cef_verify_ok)
unset(_driscord_cef_verify_err)
unset(_driscord_cef_library_rel)
unset(_driscord_cef_pin_json)
unset(_driscord_cef_target)
option(USE_SANDBOX "Build with the CEF sandbox enabled" ON)
if(NOT USE_SANDBOX)
    message(FATAL_ERROR "The CEF activity prototype requires USE_SANDBOX=ON")
endif()

# Configure the dependency after the caller has selected its toolchain/cache.
# CEF's FindCEF clears some global flags with Ninja; these must never replace
# the application's target, sysroot, language standard or linker settings.
find_program(DRISCORD_CEF_CCACHE NAMES ccache REQUIRED)
set(CMAKE_C_COMPILER_LAUNCHER "${DRISCORD_CEF_CCACHE}" CACHE STRING "C compiler launcher" FORCE)
set(CMAKE_CXX_COMPILER_LAUNCHER "${DRISCORD_CEF_CCACHE}" CACHE STRING "C++ compiler launcher" FORCE)
if(APPLE)
    set(CMAKE_OBJCXX_COMPILER_LAUNCHER "${DRISCORD_CEF_CCACHE}" CACHE STRING "Objective-C++ compiler launcher" FORCE)
    enable_language(OBJCXX)
endif()
set(_driscord_cef_saved_variables
    CMAKE_C_FLAGS CMAKE_CXX_FLAGS CMAKE_OBJCXX_FLAGS
    CMAKE_CXX_STANDARD CMAKE_CXX_STANDARD_REQUIRED CMAKE_CXX_EXTENSIONS
    CMAKE_OSX_SYSROOT CMAKE_OSX_DEPLOYMENT_TARGET CMAKE_OSX_ARCHITECTURES
    CMAKE_POSITION_INDEPENDENT_CODE CMAKE_MSVC_RUNTIME_LIBRARY PROJECT_ARCH)
foreach(_language IN ITEMS C CXX OBJCXX)
    foreach(_configuration IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        list(APPEND _driscord_cef_saved_variables "CMAKE_${_language}_FLAGS_${_configuration}")
    endforeach()
endforeach()
foreach(_kind IN ITEMS EXE SHARED MODULE)
    list(APPEND _driscord_cef_saved_variables "CMAKE_${_kind}_LINKER_FLAGS")
    foreach(_configuration IN ITEMS DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        list(APPEND _driscord_cef_saved_variables "CMAKE_${_kind}_LINKER_FLAGS_${_configuration}")
    endforeach()
endforeach()
foreach(_variable IN LISTS _driscord_cef_saved_variables)
    if(DEFINED ${_variable})
        set("_driscord_cef_defined_${_variable}" TRUE)
    else()
        set("_driscord_cef_defined_${_variable}" FALSE)
    endif()
    set("_driscord_cef_saved_${_variable}" "${${_variable}}")
endforeach()
list(PREPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
    set(PROJECT_ARCH arm64)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(PROJECT_ARCH x86_64)
else()
    set(PROJECT_ARCH x86)
endif()
find_package(CEF REQUIRED)
foreach(_variable IN LISTS _driscord_cef_saved_variables)
    if(_driscord_cef_defined_${_variable})
        set(${_variable} "${_driscord_cef_saved_${_variable}}")
    else()
        unset(${_variable})
        unset(${_variable} CACHE)
    endif()
endforeach()

unset(_driscord_cef_expected_version)
unset(_driscord_cef_expected_commit)
if(WIN32 AND NOT CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT CMAKE_CONFIGURATION_TYPES)
    message(FATAL_ERROR "The CEF 156 Windows bootstrap requires CMAKE_BUILD_TYPE=Release")
endif()

list(FILTER CEF_CXX_COMPILER_FLAGS EXCLUDE REGEX "^[-/]std[:=]")
if(WIN32)
    # CEF enables debug information even for its Release wrapper by default.
    list(FILTER CEF_COMPILER_FLAGS EXCLUDE REGEX "^/Z[7iI]$")
    list(APPEND CEF_COMPILER_FLAGS "$<$<NOT:$<CONFIG:Release>>:${CEF_DEBUG_INFO_FLAG}>")
endif()
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    list(REMOVE_ITEM CEF_COMPILER_FLAGS "/MP")
elseif(APPLE)
    list(FILTER CEF_COMPILER_FLAGS EXCLUDE REGEX "^-mmacosx-version-min=")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(REMOVE_ITEM CEF_LINKER_FLAGS "-Wl,-rpath,.")
endif()
add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" "${CMAKE_BINARY_DIR}/cef/libcef_dll_wrapper")
set_target_properties(libcef_dll_wrapper PROPERTIES
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_compile_definitions(libcef_dll_wrapper PRIVATE CEF_API_VERSION=CEF_API_VERSION_LAST)
if(WIN32 AND NOT CMAKE_HOST_WIN32)
    set(_driscord_cef_compat "${CMAKE_BINARY_DIR}/cef/sdk-compat")
    file(MAKE_DIRECTORY "${_driscord_cef_compat}")
    file(WRITE "${_driscord_cef_compat}/Softpub.h" "#pragma once\n#include_next <softpub.h>\n")
    file(MAKE_DIRECTORY "${_driscord_cef_compat}/GL")
    file(WRITE "${_driscord_cef_compat}/GL/gl.h" "#pragma once\n#include_next <gl/GL.h>\n")
    set_source_files_properties(
        "${CEF_LIBCEF_DLL_WRAPPER_PATH}/wrapper/cef_certificate_util_win.cc"
        TARGET_DIRECTORY libcef_dll_wrapper
        PROPERTIES COMPILE_OPTIONS "-I${_driscord_cef_compat}")
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(libcef_dll_wrapper PRIVATE
        -Wno-missing-field-initializers -Wno-undefined-var-template
        "$<$<PLATFORM_ID:Windows>:-Wno-cast-function-type-mismatch>")
endif()
if(APPLE)
    set_target_properties(libcef_dll_wrapper PROPERTIES
        OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
    target_compile_options(libcef_dll_wrapper PRIVATE
        "$<$<COMPILE_LANGUAGE:OBJCXX>:${CEF_COMPILER_FLAGS};${CEF_CXX_COMPILER_FLAGS}>")
endif()

add_library(driscord_cef INTERFACE)
target_include_directories(driscord_cef SYSTEM INTERFACE "${CEF_INCLUDE_PATH}")
target_compile_definitions(driscord_cef INTERFACE
    DRISCORD_CEF_ACTIVITIES=1 CEF_API_VERSION=CEF_API_VERSION_LAST)
target_link_libraries(driscord_cef INTERFACE libcef_dll_wrapper ${CEF_STANDARD_LIBS})
if(WIN32)
    target_compile_definitions(driscord_cef INTERFACE CEF_USE_BOOTSTRAP=1 NOMINMAX WIN32_LEAN_AND_MEAN)
    # Bootstrap controls when sandbox child processes may load these modules.
    # Use the SDK's precise delay-load list without its broad compiler flags.
    target_link_options(driscord_cef INTERFACE ${CEF_DELAYLOAD_FLAGS})
    target_link_libraries(driscord_cef INTERFACE "${CEF_LIB_RELEASE}" delayimp)
elseif(APPLE)
    target_compile_definitions(driscord_cef INTERFACE CEF_USE_SANDBOX=1)
else()
    target_link_libraries(driscord_cef INTERFACE gbm ${CMAKE_DL_LIBS})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(driscord_cef_process INTERFACE)
        target_link_libraries(driscord_cef_process INTERFACE driscord_cef "${CEF_LIB_RELEASE}")
        target_sources(driscord_cef INTERFACE
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefMallinfo_linux.cpp")
        target_link_options(driscord_cef INTERFACE "LINKER:--export-dynamic-symbol=mallinfo")
    endif()
endif()

function(_driscord_stage_cef_mac target)
    # The existing Qt target stays a bare executable. Build a separate local
    # bundle with CEF's signed framework and process-specific helper bundles.
    set(_app "${CMAKE_CURRENT_BINARY_DIR}/cef-runtime/${DRISCORD_CLIENT_MAC_BUNDLE}")
    set(DRISCORD_CEF_MAC_APP_DIR "${_app}" PARENT_SCOPE)
    set_target_properties(${target} PROPERTIES
        OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
    # Strip at link time, before the linker creates the ad-hoc signature.
    target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:LINKER:-S,-x>")
    set(_plist "${CMAKE_CURRENT_BINARY_DIR}/cef/Driscord-Info.plist")
    configure_file("${CMAKE_SOURCE_DIR}/client/packaging/macos/Info.plist.in" "${_plist}" @ONLY)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_app}/Contents/MacOS" "${_app}/Contents/Resources"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${target}>" "${_app}/Contents/MacOS/driscord_client"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_plist}" "${_app}/Contents/Info.plist"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/client/packaging/macos/driscord.icns" "${_app}/Contents/Resources/driscord.icns"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_ROOT}/LICENSE.txt" "${_app}/Contents/Resources/CEF-LICENSE.txt"
        VERBATIM)
    COPY_MAC_FRAMEWORK(${target} "${CEF_BINARY_DIR}" "${_app}")
    foreach(_suffix IN LISTS CEF_HELPER_APP_SUFFIXES)
        string(REPLACE ":" ";" _parts "${_suffix}")
        list(GET _parts 0 _name_suffix)
        list(GET _parts 1 _target_suffix)
        list(GET _parts 2 _identifier_suffix)
        set(_helper "driscord_cef_helper${_target_suffix}")
        set(_name "${DRISCORD_CLIENT_APP_NAME} Helper${_name_suffix}")
        set(_helper_plist "${CMAKE_CURRENT_BINARY_DIR}/cef/${_helper}-Info.plist")
        file(WRITE "${_helper_plist}" "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>\n<key>CFBundleExecutable</key><string>${_name}</string>\n<key>CFBundleIdentifier</key><string>${DRISCORD_CLIENT_APPLICATION_ID}.helper${_identifier_suffix}</string>\n<key>CFBundleName</key><string>${_name}</string>\n<key>CFBundleDisplayName</key><string>${_name}</string>\n<key>CFBundleIconFile</key><string>driscord.icns</string>\n<key>CFBundlePackageType</key><string>APPL</string>\n<key>CFBundleVersion</key><string>${DRISCORD_VERSION_CORE}</string>\n<key>CFBundleShortVersionString</key><string>${DRISCORD_VERSION_CORE}</string>\n<key>LSBackgroundOnly</key><true/>\n<key>LSMinimumSystemVersion</key><string>${CMAKE_OSX_DEPLOYMENT_TARGET}</string>\n<key>NSPrincipalClass</key><string>NSApplication</string>\n</dict></plist>\n")
        add_executable(${_helper} MACOSX_BUNDLE
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityHelperMac.mm"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityProcess.cpp"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/ActivityVideoFrame.cpp")
        SET_EXECUTABLE_TARGET_PROPERTIES(${_helper})
        set_target_properties(${_helper} PROPERTIES
            OUTPUT_NAME "${_name}" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cef/helpers"
            MACOSX_BUNDLE_INFO_PLIST "${_helper_plist}"
            AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
            CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
            OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
        target_include_directories(${_helper} PRIVATE "${CMAKE_SOURCE_DIR}/client/app" "${CMAKE_SOURCE_DIR}/client/core" "${CMAKE_SOURCE_DIR}/shared")
        target_compile_options(${_helper} PRIVATE
            "$<$<COMPILE_LANGUAGE:OBJCXX>:${CEF_COMPILER_FLAGS};${CEF_CXX_COMPILER_FLAGS}>")
        target_link_libraries(${_helper} PRIVATE driscord_cef)
        target_link_options(${_helper} PRIVATE "$<$<CONFIG:Release>:LINKER:-S,-x>")
        add_custom_command(TARGET ${_helper} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:${_helper}>/Resources"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${CMAKE_SOURCE_DIR}/client/packaging/macos/driscord.icns"
                "$<TARGET_BUNDLE_CONTENT_DIR:${_helper}>/Resources/driscord.icns"
            VERBATIM)
        add_dependencies(${target} ${_helper})
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_BUNDLE_DIR:${_helper}>"
                "${_app}/Contents/Frameworks/${_name}.app"
            VERBATIM)
        if(DRISCORD_ENABLE_PACKAGING)
            install(DIRECTORY "$<TARGET_BUNDLE_DIR:${_helper}>"
                DESTINATION "${DRISCORD_CLIENT_MAC_BUNDLE}/Contents/Frameworks" USE_SOURCE_PERMISSIONS COMPONENT Runtime)
        endif()
    endforeach()
    if(DRISCORD_ENABLE_PACKAGING)
        install(DIRECTORY "${CEF_BINARY_DIR}/Chromium Embedded Framework.framework"
            DESTINATION "${DRISCORD_CLIENT_MAC_BUNDLE}/Contents/Frameworks" USE_SOURCE_PERMISSIONS COMPONENT Runtime)
        install(FILES "${CEF_ROOT}/LICENSE.txt" DESTINATION "${DRISCORD_CLIENT_MAC_BUNDLE}/Contents/Resources"
            RENAME CEF-LICENSE.txt COMPONENT Runtime)
    endif()
endfunction()

function(driscord_stage_cef_activities target)
    target_link_libraries(${target} PRIVATE driscord_cef)
    if(WIN32 AND NOT CMAKE_HOST_WIN32)
        # Qt's public QSG texture headers use GL/gl.h, while the Windows SDK
        # extracted on a case-sensitive cross-build host provides gl/GL.h.
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityBrowser.cpp"
            TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_OPTIONS "-I${_driscord_cef_compat}")
    endif()
    if(WIN32)
        set(DRISCORD_CEF_BOOTSTRAP_PATH "$<TARGET_FILE_DIR:${target}>/driscord_client.exe" PARENT_SCOPE)
        add_library(driscord_cef_helper SHARED
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityHelperWin.cpp"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityProcess.cpp"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/ActivityVideoFrame.cpp")
        set_target_properties(driscord_cef_helper PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
        target_include_directories(driscord_cef_helper PRIVATE "${CMAKE_SOURCE_DIR}/client/app" "${CMAKE_SOURCE_DIR}/client/core" "${CMAKE_SOURCE_DIR}/shared")
        target_link_libraries(driscord_cef_helper PRIVATE driscord_cef)
        driscord_add_windows_brand(driscord_cef_helper "${DRISCORD_CLIENT_APP_NAME} Helper")
        driscord_brand_windows_bootstrap(driscord_cef_helper driscord_cef_helper "${DRISCORD_CLIENT_APP_NAME} Helper")
        add_dependencies(${target} driscord_cef_helper)
        driscord_brand_windows_bootstrap(${target} driscord_client "${DRISCORD_CLIENT_APP_NAME}")
        COPY_FILES(${target} "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "$<TARGET_FILE_DIR:${target}>")
        COPY_RESOURCES(${target} "${CEF_RESOURCE_FILES}" "" "${CEF_RESOURCE_DIR}" "$<TARGET_FILE_DIR:${target}>")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${CEF_ROOT}/LICENSE.txt" "$<TARGET_FILE_DIR:${target}>/CEF-LICENSE.txt"
            VERBATIM)
        if(CMAKE_HOST_WIN32)
            set(CEF_TARGET_OUT_DIR "$<TARGET_FILE_DIR:${target}>")
            SET_LPAC_ACLS(${target})
        endif()
        if(DRISCORD_ENABLE_PACKAGING)
            install(PROGRAMS "$<TARGET_FILE_DIR:${target}>/driscord_client.exe" DESTINATION . COMPONENT Runtime)
            install(TARGETS driscord_cef_helper RUNTIME DESTINATION . COMPONENT Runtime)
            install(PROGRAMS "$<TARGET_FILE_DIR:driscord_cef_helper>/driscord_cef_helper.exe" DESTINATION . COMPONENT Runtime)
            foreach(_file IN LISTS CEF_BINARY_FILES)
                install(FILES "${CEF_BINARY_DIR}/${_file}" DESTINATION . COMPONENT Runtime)
            endforeach()
            install(DIRECTORY "${CEF_RESOURCE_DIR}/" DESTINATION . COMPONENT Runtime)
            install(FILES "${CEF_ROOT}/LICENSE.txt" DESTINATION . RENAME CEF-LICENSE.txt COMPONENT Runtime)
        endif()
    elseif(APPLE)
        _driscord_stage_cef_mac(${target})
        set(DRISCORD_CEF_MAC_APP_DIR "${DRISCORD_CEF_MAC_APP_DIR}" PARENT_SCOPE)
    else()
        set(_runtime "$<TARGET_FILE_DIR:${target}>/cef")
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(_cef_api "${CMAKE_BINARY_DIR}/generated/cef_linux_api.inc")
        set(_cef_generator "${CMAKE_SOURCE_DIR}/scripts/gen_cef_linux_api.py")
        file(GLOB_RECURSE _cef_headers CONFIGURE_DEPENDS "${CEF_ROOT}/include/*.h")
        add_custom_command(OUTPUT "${_cef_api}"
            COMMAND "${Python3_EXECUTABLE}" "${_cef_generator}"
                --sdk "${CEF_ROOT}" --output "${_cef_api}"
                "${DRISCORD_CEF_CCACHE}" "${CMAKE_CXX_COMPILER}"
            DEPENDS "${_cef_generator}" ${_cef_headers}
            VERBATIM)
        target_sources(${target} PRIVATE "${_cef_api}"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefLibrary_linux.cpp")

        add_executable(driscord_cef_helper
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityHelper.cpp"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/CefActivityProcess.cpp"
            "${CMAKE_SOURCE_DIR}/client/app/activities/cef/ActivityVideoFrame.cpp")
        set_target_properties(driscord_cef_helper PROPERTIES
            AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cef"
            BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "$ORIGIN")
        target_include_directories(driscord_cef_helper PRIVATE "${CMAKE_SOURCE_DIR}/client/app" "${CMAKE_SOURCE_DIR}/client/core" "${CMAKE_SOURCE_DIR}/shared")
        target_link_libraries(driscord_cef_helper PRIVATE driscord_cef_process)
        add_dependencies(${target} driscord_cef_helper)
        COPY_FILES(${target} "${CEF_BINARY_FILES}" "${CEF_BINARY_DIR}" "${_runtime}")
        COPY_RESOURCES(${target} "${CEF_RESOURCE_FILES}" "" "${CEF_RESOURCE_DIR}" "${_runtime}")
        SET_LINUX_SUID_PERMISSIONS(${target} "${_runtime}/chrome-sandbox")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${CEF_ROOT}/LICENSE.txt" "${_runtime}/CEF-LICENSE.txt"
            VERBATIM)
        if(DRISCORD_ENABLE_PACKAGING)
            install(TARGETS driscord_cef_helper RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}/cef" COMPONENT Runtime)
            foreach(_file IN LISTS CEF_BINARY_FILES)
                # Exclude CEF's bundled Vulkan loader so the package never shadows the host libvulkan.so.1.
                if(_file MATCHES "^libvulkan[.]so([.][0-9]+)*$")
                    continue()
                elseif(_file STREQUAL "chrome-sandbox")
                    install(PROGRAMS "${CEF_BINARY_DIR}/${_file}" DESTINATION "${CMAKE_INSTALL_BINDIR}/cef" COMPONENT Runtime)
                else()
                    install(FILES "${CEF_BINARY_DIR}/${_file}" DESTINATION "${CMAKE_INSTALL_BINDIR}/cef" COMPONENT Runtime)
                endif()
            endforeach()
            install(DIRECTORY "${CEF_RESOURCE_DIR}/" DESTINATION "${CMAKE_INSTALL_BINDIR}/cef" COMPONENT Runtime)
            install(FILES "${CEF_ROOT}/LICENSE.txt" DESTINATION "${CMAKE_INSTALL_BINDIR}/cef" RENAME CEF-LICENSE.txt COMPONENT Runtime)
            set(_cef_module_resources ${CEF_RESOURCE_FILES})
            foreach(_file IN LISTS CEF_BINARY_FILES)
                if(_file MATCHES "\\.(bin|dat|pak)$")
                    list(APPEND _cef_module_resources "${_file}")
                endif()
            endforeach()
            list(REMOVE_DUPLICATES _cef_module_resources)
            install(CODE "include(\"${CMAKE_SOURCE_DIR}/cmake/packaging/StageCefModuleResources.cmake\")
                driscord_stage_cef_module_resources(
                    \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\"
                    \"${CMAKE_INSTALL_BINDIR}/cef\" \"${CMAKE_INSTALL_LIBDIR}\"
                    \"${_cef_module_resources}\")" COMPONENT Runtime)
        endif()
    endif()
endfunction()
