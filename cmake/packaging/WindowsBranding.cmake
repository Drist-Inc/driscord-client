include_guard(GLOBAL)

if(NOT WIN32)
    return()
endif()

enable_language(RC)

function(_driscord_windows_resource output filename description file_type)
    set(_source_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../..")
    set(DRISCORD_RESOURCE_ICON "${_source_root}/client/packaging/windows/driscord.ico")
    set(DRISCORD_RESOURCE_FILENAME "${filename}")
    set(DRISCORD_RESOURCE_DESCRIPTION "${description}")
    set(DRISCORD_RESOURCE_FILE_TYPE "${file_type}")
    set(_resource "${CMAKE_CURRENT_BINARY_DIR}/windows-resources/${filename}.rc")
    configure_file("${_source_root}/client/packaging/windows/app.rc.in" "${_resource}" @ONLY)
    set_source_files_properties("${_resource}" PROPERTIES OBJECT_DEPENDS "${DRISCORD_RESOURCE_ICON}")
    set(${output} "${_resource}" PARENT_SCOPE)
endfunction()

function(driscord_add_windows_brand target description)
    get_target_property(_type ${target} TYPE)
    if(_type STREQUAL "SHARED_LIBRARY" OR _type STREQUAL "MODULE_LIBRARY")
        set(_filename "${target}${CMAKE_SHARED_LIBRARY_SUFFIX}")
        set(_file_type 2)
    else()
        set(_filename "${target}${CMAKE_EXECUTABLE_SUFFIX}")
        set(_file_type 1)
    endif()
    _driscord_windows_resource(_resource "${_filename}" "${description}" ${_file_type})
    target_sources(${target} PRIVATE "${_resource}")
endfunction()

function(driscord_brand_windows_bootstrap target filename description)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    _driscord_windows_resource(_resource "${filename}.exe" "${description}" 1)
    set(_resources_target "${target}_bootstrap_resources")
    add_library(${_resources_target} OBJECT "${_resource}")
    set_target_properties(${_resources_target} PROPERTIES
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF LINKER_LANGUAGE CXX)
    add_dependencies(${target} ${_resources_target})
    set(_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../scripts/brand_windows_bootstrap.py")
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        "${_script}" "${CEF_BINARY_DIR}/bootstrap.exe" "$<TARGET_OBJECTS:${_resources_target}>")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${Python3_EXECUTABLE}" "${_script}"
            --bootstrap "${CEF_BINARY_DIR}/bootstrap.exe"
            --resources "$<TARGET_OBJECTS:${_resources_target}>"
            --output "$<TARGET_FILE_DIR:${target}>/${filename}.exe"
        COMMAND_EXPAND_LISTS VERBATIM)
endfunction()
