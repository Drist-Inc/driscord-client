include("${CMAKE_CURRENT_LIST_DIR}/VerifyPackageCommon.cmake")

driscord_require_variables("AppImage package script"
    CPACK_TEMPORARY_DIRECTORY
    CPACK_TOPLEVEL_DIRECTORY
    CPACK_PACKAGE_FILE_NAME
    CPACK_DRISCORD_APPIMAGE_RUNTIME)

file(READ "${CPACK_DRISCORD_APPIMAGE_RUNTIME}" _driscord_runtime_magic
    OFFSET 8 LIMIT 3 HEX)
if(NOT _driscord_runtime_magic STREQUAL "414902")
    message(FATAL_ERROR
        "Not a type-2 AppImage runtime (missing AI\\x02 magic): "
        "${CPACK_DRISCORD_APPIMAGE_RUNTIME}")
endif()

driscord_find_staged_file(_driscord_staged_executable
    "${CPACK_TEMPORARY_DIRECTORY}" bin/driscord_client bin/driscord_client)
get_filename_component(_driscord_bin_dir
    "${_driscord_staged_executable}" DIRECTORY)
get_filename_component(_driscord_appdir "${_driscord_bin_dir}" DIRECTORY)

find_program(_driscord_mksquashfs NAMES mksquashfs REQUIRED)

set(_driscord_squashfs "${CPACK_TOPLEVEL_DIRECTORY}/payload.squashfs")
file(REMOVE "${_driscord_squashfs}")
# mksquashfs honors SOURCE_DATE_EPOCH natively (setting mkfs time and clamping
# inode timestamps) and rejects -mkfs-time when SOURCE_DATE_EPOCH is set.
driscord_run_checked(_driscord_ignored mksquashfs
    "${_driscord_mksquashfs}" "${_driscord_appdir}" "${_driscord_squashfs}"
        -comp zstd -Xcompression-level 19
        -root-owned -noappend -no-xattrs -quiet)

set(_driscord_appimage
    "${CPACK_TOPLEVEL_DIRECTORY}/${CPACK_PACKAGE_FILE_NAME}.AppImage")
file(REMOVE "${_driscord_appimage}")
execute_process(
    COMMAND ${CMAKE_COMMAND} -E cat
        "${CPACK_DRISCORD_APPIMAGE_RUNTIME}" "${_driscord_squashfs}"
    OUTPUT_FILE "${_driscord_appimage}"
    RESULT_VARIABLE _driscord_cat_result
    ERROR_VARIABLE _driscord_cat_error)
if(NOT _driscord_cat_result EQUAL 0)
    message(FATAL_ERROR
        "Concatenating runtime and squashfs failed: ${_driscord_cat_error}")
endif()
file(REMOVE "${_driscord_squashfs}")
file(CHMOD "${_driscord_appimage}" PERMISSIONS
    OWNER_READ OWNER_WRITE OWNER_EXECUTE
    GROUP_READ GROUP_EXECUTE
    WORLD_READ WORLD_EXECUTE)

set(_driscord_smoke_dir "${CPACK_TOPLEVEL_DIRECTORY}/appimage-smoke")
file(REMOVE_RECURSE "${_driscord_smoke_dir}")
file(MAKE_DIRECTORY "${_driscord_smoke_dir}")
execute_process(
    COMMAND "${_driscord_appimage}" --appimage-extract
    WORKING_DIRECTORY "${_driscord_smoke_dir}"
    RESULT_VARIABLE _driscord_extract_result
    OUTPUT_QUIET
    ERROR_VARIABLE _driscord_extract_error)
if(NOT _driscord_extract_result EQUAL 0)
    message(FATAL_ERROR
        "AppImage self-extraction failed: ${_driscord_extract_error}")
endif()
driscord_probe_version(_driscord_probe_output
    "${_driscord_smoke_dir}/squashfs-root/AppRun" "Extracted AppImage")
driscord_run_checked(_driscord_runtime "Verify extracted Linux runtime"
    "${CPACK_DRISCORD_PYTHON3}" "${CMAKE_CURRENT_LIST_DIR}/../../scripts/prepare_linux_package.py"
    "${_driscord_smoke_dir}/squashfs-root")
file(REMOVE_RECURSE "${_driscord_smoke_dir}")

set(_driscord_report "${CPACK_PACKAGE_DIRECTORY}/${CPACK_PACKAGE_FILE_NAME}-payload.json")
file(READ "${_driscord_report}" _driscord_inventory)
file(SIZE "${_driscord_appimage}" _driscord_appimage_bytes)
string(JSON _driscord_inventory SET "${_driscord_inventory}" appimage_bytes "${_driscord_appimage_bytes}")
file(WRITE "${_driscord_report}" "${_driscord_inventory}\n")
message(STATUS "Assembled ${_driscord_appimage} (${_driscord_probe_output})")
set(CPACK_EXTERNAL_BUILT_PACKAGES "${_driscord_appimage}")
