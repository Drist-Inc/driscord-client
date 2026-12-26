# The portable client package: CPack stages the Runtime component, the
# platform's VerifyPackage*.cmake gates the staged tree, then the generator
# (ZIP, or the AppImage External script on Linux) produces the artifact.

if(NOT BUILD_QT_CLIENT)
    message(FATAL_ERROR "DRISCORD_ENABLE_PACKAGING requires BUILD_QT_CLIENT=ON")
endif()
driscord_require_client_platform("The release package")

driscord_cache_from_env(DRISCORD_RELEASE_STAGING PATH
    "${CMAKE_BINARY_DIR}/packages" "Directory for generated release artifacts")

if(WIN32)
    option(DRISCORD_WINDOWS_PACKAGE_ZIP
        "Build the legacy Windows .zip archive alongside the NSIS -setup.exe installer"
        OFF)
    set(_driscord_package_basename
        "driscord-client-${DRISCORD_VERSION_DISPLAY}-windows-x86_64")
    set(_driscord_pre_build_scripts
        "${CMAKE_SOURCE_DIR}/cmake/packaging/VerifyPackageWindows.cmake")
    find_program(DRISCORD_MAKENSIS makensis)
    if(NOT DRISCORD_MAKENSIS)
        if(NOT DRISCORD_WINDOWS_PACKAGE_ZIP)
            message(FATAL_ERROR
                "makensis (NSIS 3, apt package nsis) is required to build the Windows -setup.exe installer; "
                "set DRISCORD_MAKENSIS or enable DRISCORD_WINDOWS_PACKAGE_ZIP=ON for a legacy zip build")
        endif()
        message(WARNING
            "makensis (NSIS 3, apt package nsis) not found: the Windows installer is skipped; "
            "set DRISCORD_MAKENSIS to build it")
    else()
        set(CPACK_DRISCORD_MAKENSIS "${DRISCORD_MAKENSIS}")
        set(CPACK_DRISCORD_NSIS_SCRIPT "${CMAKE_SOURCE_DIR}/client/packaging/windows/installer.nsi")
        set(CPACK_DRISCORD_VERSION_CORE "${DRISCORD_VERSION_CORE}")
        set(CPACK_DRISCORD_APP_NAME "${DRISCORD_CLIENT_APP_NAME}")
        set(CPACK_DRISCORD_STORAGE_NAME "${DRISCORD_CLIENT_STORAGE_NAME}")
        set(CPACK_DRISCORD_INVITE_SCHEME "${DRISCORD_CLIENT_INVITE_SCHEME}")
    endif()
    if(DRISCORD_WINDOWS_PACKAGE_ZIP)
        set(CPACK_GENERATOR "ZIP")
        if(DRISCORD_MAKENSIS)
            list(APPEND _driscord_pre_build_scripts "${CMAKE_SOURCE_DIR}/cmake/packaging/PackageWindowsInstaller.cmake")
        endif()
    else()
        set(CPACK_GENERATOR "External")
        set(CPACK_EXTERNAL_ENABLE_STAGING ON)
        set(CPACK_EXTERNAL_PACKAGE_SCRIPT
            "${CMAKE_SOURCE_DIR}/cmake/packaging/PackageWindowsInstaller.cmake")
    endif()
elseif(APPLE)
    # A zip, not a disk image: this host cannot build HFS+/APFS images, and
    # the updater extracts it with the system tar like the Windows one. It
    # holds Driscord.app alone, so unpacking adds nothing beside the bundle.
    set(CPACK_GENERATOR "ZIP")
    set(_driscord_package_basename
        "driscord-client-${DRISCORD_VERSION_DISPLAY}-macos-arm64")
    set(_driscord_pre_build_scripts
        "${CMAKE_SOURCE_DIR}/cmake/packaging/VerifyPackageMacos.cmake")
    set(CPACK_DRISCORD_LIPO "${DRISCORD_LIPO}")
    set(CPACK_DRISCORD_OTOOL "${DRISCORD_OTOOL}")
    set(CPACK_DRISCORD_MAC_BUNDLE "${DRISCORD_CLIENT_MAC_BUNDLE}")
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    set(CPACK_DRISCORD_PYTHON3 "${Python3_EXECUTABLE}")
else()
    set(CPACK_GENERATOR "External")
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    set(CPACK_DRISCORD_PYTHON3 "${Python3_EXECUTABLE}")
    set(_driscord_package_basename
        "driscord-client-${DRISCORD_VERSION_DISPLAY}-linux-x86_64")
    set(_driscord_pre_build_scripts
        "${CMAKE_SOURCE_DIR}/cmake/packaging/PrepareLinuxPackage.cmake"
        "${CMAKE_SOURCE_DIR}/cmake/packaging/VerifyPackage.cmake")
    set(CPACK_EXTERNAL_ENABLE_STAGING ON)
    set(CPACK_EXTERNAL_PACKAGE_SCRIPT
        "${CMAKE_SOURCE_DIR}/cmake/packaging/PackageAppImage.cmake")
    driscord_cache_from_env(DRISCORD_APPIMAGE_RUNTIME FILEPATH
        "${CMAKE_SOURCE_DIR}/.cache/appimage-runtime-x86_64"
        "Static type-2 AppImage runtime prepended to the squashfs payload")
    if(NOT EXISTS "${DRISCORD_APPIMAGE_RUNTIME}")
        message(FATAL_ERROR
            "DRISCORD_APPIMAGE_RUNTIME is missing: "
            "${DRISCORD_APPIMAGE_RUNTIME}")
    endif()
    set(CPACK_DRISCORD_APPIMAGE_RUNTIME "${DRISCORD_APPIMAGE_RUNTIME}")
endif()
set(CPACK_PACKAGE_NAME "driscord-client")
set(CPACK_DRISCORD_CEF_ROOT "${CEF_ROOT}")
set(CPACK_PACKAGE_VENDOR "Driscord")
set(CPACK_PACKAGE_VERSION "${DRISCORD_VERSION_DISPLAY}")
set(CPACK_PACKAGE_FILE_NAME "${_driscord_package_basename}")
set(CPACK_PACKAGE_DIRECTORY "${DRISCORD_RELEASE_STAGING}")
set(CPACK_PACKAGE_CHECKSUM "SHA256")
set(CPACK_MONOLITHIC_INSTALL OFF)
set(CPACK_COMPONENTS_ALL Runtime)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
set(CPACK_ARCHIVE_FILE_NAME "${_driscord_package_basename}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_PRE_BUILD_SCRIPTS "${_driscord_pre_build_scripts}")
include(CPack)
unset(_driscord_pre_build_scripts)
unset(_driscord_package_basename)
