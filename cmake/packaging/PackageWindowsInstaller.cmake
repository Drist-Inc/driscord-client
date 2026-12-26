# The Windows installer, from the staged tree: run by CPack either as an
# External package script (default, -setup.exe only) or as a pre-build script
# alongside the legacy .zip bridge build after VerifyPackageWindows.cmake.
# Writes <package>-setup.exe and its .sha256 in CPACK_PACKAGE_DIRECTORY.

include("${CMAKE_CURRENT_LIST_DIR}/VerifyPackageCommon.cmake")

if(DEFINED CPACK_TEMPORARY_INSTALL_DIRECTORY)
    set(_driscord_staging_root "${CPACK_TEMPORARY_INSTALL_DIRECTORY}")
elseif(DEFINED CPACK_TEMPORARY_DIRECTORY)
    set(_driscord_staging_root "${CPACK_TEMPORARY_DIRECTORY}")
else()
    message(FATAL_ERROR
        "Windows installer script requires CPACK_TEMPORARY_INSTALL_DIRECTORY or CPACK_TEMPORARY_DIRECTORY")
endif()

driscord_require_variables("Windows installer script"
    CPACK_PACKAGE_DIRECTORY
    CPACK_PACKAGE_FILE_NAME
    CPACK_PACKAGE_VERSION
    CPACK_DRISCORD_MAKENSIS
    CPACK_DRISCORD_NSIS_SCRIPT
    CPACK_DRISCORD_VERSION_CORE
    CPACK_DRISCORD_APP_NAME
    CPACK_DRISCORD_STORAGE_NAME
    CPACK_DRISCORD_INVITE_SCHEME)

driscord_find_staged_file(_driscord_executable
    "${_driscord_staging_root}" driscord_client.exe
    driscord_client.exe)
get_filename_component(_driscord_package_root "${_driscord_executable}" DIRECTORY)

set(_driscord_installer
    "${CPACK_PACKAGE_DIRECTORY}/${CPACK_PACKAGE_FILE_NAME}-setup.exe")
file(MAKE_DIRECTORY "${CPACK_PACKAGE_DIRECTORY}")
execute_process(
    COMMAND "${CPACK_DRISCORD_MAKENSIS}" -V2 -WX
        "-DSOURCE=${_driscord_package_root}"
        "-DOUTFILE=${_driscord_installer}"
        "-DVERSION=${CPACK_PACKAGE_VERSION}"
        "-DVERSION_CORE=${CPACK_DRISCORD_VERSION_CORE}"
        "-DAPP=${CPACK_DRISCORD_APP_NAME}"
        "-DAPP_KEY=${CPACK_DRISCORD_STORAGE_NAME}"
        "-DSCHEME=${CPACK_DRISCORD_INVITE_SCHEME}"
        "${CPACK_DRISCORD_NSIS_SCRIPT}"
    RESULT_VARIABLE _driscord_result
    OUTPUT_VARIABLE _driscord_output
    ERROR_VARIABLE _driscord_output)
if(NOT _driscord_result EQUAL 0 OR NOT EXISTS "${_driscord_installer}")
    message(FATAL_ERROR "makensis failed (${_driscord_result}):\n${_driscord_output}")
endif()

file(SHA256 "${_driscord_installer}" _driscord_hash)
get_filename_component(_driscord_installer_name "${_driscord_installer}" NAME)
file(WRITE "${_driscord_installer}.sha256" "${_driscord_hash}  ${_driscord_installer_name}\n")
message(STATUS "Windows installer: ${_driscord_installer}")
set(CPACK_EXTERNAL_BUILT_PACKAGES "${_driscord_installer}")
