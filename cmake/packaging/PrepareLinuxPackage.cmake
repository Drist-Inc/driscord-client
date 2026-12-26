include("${CMAKE_CURRENT_LIST_DIR}/VerifyPackageCommon.cmake")
driscord_find_staged_file(_executable
    "${CPACK_TEMPORARY_INSTALL_DIRECTORY}" bin/driscord_client bin/driscord_client)
get_filename_component(_bin "${_executable}" DIRECTORY)
get_filename_component(_root "${_bin}" DIRECTORY)
driscord_run_checked(_report "Prepare Linux runtime"
    "${CPACK_DRISCORD_PYTHON3}" "${CMAKE_CURRENT_LIST_DIR}/../../scripts/prepare_linux_package.py"
    "${_root}" --output-prefix "${CPACK_PACKAGE_DIRECTORY}/${CPACK_PACKAGE_FILE_NAME}")
message(STATUS "${_report}")
