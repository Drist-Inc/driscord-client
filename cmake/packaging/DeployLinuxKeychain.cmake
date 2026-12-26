cmake_policy(PUSH)
cmake_policy(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../deps/LinuxSystemLibraries.cmake")

if(NOT EXISTS "${DRISCORD_KEYCHAIN_LIBSECRET}" OR "${DRISCORD_KEYCHAIN_INSTALL_LIBDIR}" STREQUAL "")
    message(FATAL_ERROR "Linux keychain deployment needs libsecret and the runtime library directory")
endif()

find_program(_driscord_keychain_readelf NAMES readelf REQUIRED)
file(GET_RUNTIME_DEPENDENCIES
    LIBRARIES "${DRISCORD_KEYCHAIN_LIBSECRET}"
    RESOLVED_DEPENDENCIES_VAR _driscord_keychain_resolved
    UNRESOLVED_DEPENDENCIES_VAR _driscord_keychain_unresolved)
if(_driscord_keychain_unresolved)
    message(FATAL_ERROR "Unresolved libsecret dependencies: ${_driscord_keychain_unresolved}")
endif()
list(PREPEND _driscord_keychain_resolved "${DRISCORD_KEYCHAIN_LIBSECRET}")
list(REMOVE_DUPLICATES _driscord_keychain_resolved)

# Index the closure by SONAME. Follow only libraries we ship: dependencies
# behind an allowed host library stay with that host library's implementation.
foreach(_driscord_keychain_file IN LISTS _driscord_keychain_resolved)
    execute_process(COMMAND "${_driscord_keychain_readelf}" -d "${_driscord_keychain_file}"
        RESULT_VARIABLE _driscord_keychain_result
        OUTPUT_VARIABLE _driscord_keychain_dynamic
        ERROR_VARIABLE _driscord_keychain_error)
    if(NOT _driscord_keychain_result EQUAL 0)
        message(FATAL_ERROR "Cannot inspect ${_driscord_keychain_file}: ${_driscord_keychain_error}")
    endif()
    string(REGEX MATCH "Library soname: \\[([^]]+)\\]" _driscord_keychain_match
        "${_driscord_keychain_dynamic}")
    if(_driscord_keychain_match)
        set(_driscord_keychain_name "${CMAKE_MATCH_1}")
    else()
        get_filename_component(_driscord_keychain_name "${_driscord_keychain_file}" NAME)
    endif()
    set("_driscord_keychain_provider_${_driscord_keychain_name}" "${_driscord_keychain_file}")
    set("_driscord_keychain_dynamic_${_driscord_keychain_name}" "${_driscord_keychain_dynamic}")
endforeach()

set(_driscord_keychain_pending libsecret-1.so.0)
set(_driscord_keychain_installed)
while(_driscord_keychain_pending)
    list(POP_FRONT _driscord_keychain_pending _driscord_keychain_name)
    if(_driscord_keychain_name IN_LIST DRISCORD_LINUX_SYSTEM_LIBRARIES OR
            _driscord_keychain_name IN_LIST _driscord_keychain_installed)
        continue()
    endif()
    if(NOT DEFINED "_driscord_keychain_provider_${_driscord_keychain_name}")
        message(FATAL_ERROR "No provider for required keychain library ${_driscord_keychain_name}")
    endif()
    file(REAL_PATH "${_driscord_keychain_provider_${_driscord_keychain_name}}" _driscord_keychain_real)
    file(INSTALL "${_driscord_keychain_real}" TYPE FILE
        DESTINATION "${CMAKE_INSTALL_PREFIX}/${DRISCORD_KEYCHAIN_INSTALL_LIBDIR}"
        RENAME "${_driscord_keychain_name}")
    list(APPEND _driscord_keychain_installed "${_driscord_keychain_name}")
    string(REGEX MATCHALL "Shared library: \\[[^]]+\\]" _driscord_keychain_needed
        "${_driscord_keychain_dynamic_${_driscord_keychain_name}}")
    list(TRANSFORM _driscord_keychain_needed REPLACE "Shared library: \\[([^]]+)\\]" "\\1")
    list(APPEND _driscord_keychain_pending ${_driscord_keychain_needed})
endwhile()

message(STATUS "Deployed Linux keychain runtime: ${_driscord_keychain_installed}")
cmake_policy(POP)
