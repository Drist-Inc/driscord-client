set(DRISCORD_VERSION_CORE "0.0.0")
set(DRISCORD_VERSION_DISPLAY "0.0.0+unknown")
set(DRISCORD_VERSION_IS_RELEASE OFF)
# A client-vX.Y.Z or client-vX.Y.Z-rc.N tag exactly, clean: a build the
# update channels publish, which checks them by itself.
set(DRISCORD_VERSION_IS_TAGGED OFF)
set(DRISCORD_COMMIT "unknown")

find_package(Git QUIET)
if(Git_FOUND AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.git")
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --verify HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
        OUTPUT_VARIABLE _driscord_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_driscord_commit MATCHES "^[0-9a-f]+$")
        set(DRISCORD_COMMIT "${_driscord_commit}")
    endif()
    if(DRISCORD_CLIENT_ENVIRONMENT STREQUAL "testing")
        set(_driscord_client_tag_pattern "client-testing-v[0-9]*.[0-9]*.[0-9]*")
        set(_driscord_legacy_tag_args)
    else()
        set(_driscord_client_tag_pattern "client-v[0-9]*.[0-9]*.[0-9]*")
        set(_driscord_legacy_tag_args --match "v[0-9]*.[0-9]*.[0-9]*")
    endif()
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" describe
            --tags --match "${_driscord_client_tag_pattern}" ${_driscord_legacy_tag_args}
            --always --dirty
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
        RESULT_VARIABLE _driscord_git_result
        OUTPUT_VARIABLE _driscord_git_describe
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)

    if(_driscord_git_result EQUAL 0)
        if(NOT "$ENV{RELEASE_TAG}" STREQUAL "")
            if(DRISCORD_CLIENT_ENVIRONMENT STREQUAL "testing")
                if(BUILD_WEB_CLIENT AND "$ENV{RELEASE_TAG}" MATCHES "^web-testing-v")
                    set(_driscord_release_prefix "web-testing-v")
                else()
                    set(_driscord_release_prefix "client-testing-v")
                endif()
            else()
                set(_driscord_release_prefix "client-v")
            endif()
            if(NOT "$ENV{RELEASE_TAG}" MATCHES "^${_driscord_release_prefix}[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.]+)?$"
                OR _driscord_git_describe MATCHES "-dirty$")
                message(FATAL_ERROR "RELEASE_TAG is invalid for this clean client build: $ENV{RELEASE_TAG}")
            endif()
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" rev-parse --verify "refs/tags/$ENV{RELEASE_TAG}^{commit}"
                WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
                RESULT_VARIABLE _driscord_tag_result
                OUTPUT_VARIABLE _driscord_tag_commit
                OUTPUT_STRIP_TRAILING_WHITESPACE
                ERROR_QUIET)
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
                WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
                OUTPUT_VARIABLE _driscord_head_commit
                OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(NOT _driscord_tag_result EQUAL 0 OR NOT _driscord_tag_commit STREQUAL _driscord_head_commit)
                message(FATAL_ERROR "RELEASE_TAG does not name the checked-out commit: $ENV{RELEASE_TAG}")
            endif()
            set(_driscord_git_describe "$ENV{RELEASE_TAG}")
        endif()
        string(REGEX REPLACE "^(client(-testing)?|web-testing)-v" "v"
            _driscord_git_describe "${_driscord_git_describe}")
        set(_driscord_git_dirty "")
        if(_driscord_git_describe MATCHES "-dirty$")
            set(_driscord_git_dirty ".dirty")
            string(REGEX REPLACE "-dirty$" "" _driscord_git_describe
                "${_driscord_git_describe}")
        endif()
        # A prerelease tag (client-v1.2.0-rc.1) keeps its suffix in the display
        # version but is not a release build: the updater and the update
        # channel compare plain X.Y.Z only.
        if(_driscord_git_describe MATCHES "^v([0-9]+\\.[0-9]+\\.[0-9]+)(-[0-9A-Za-z.]+)?$")
            set(DRISCORD_VERSION_CORE "${CMAKE_MATCH_1}")
            set(DRISCORD_VERSION_DISPLAY
                "${CMAKE_MATCH_1}${CMAKE_MATCH_2}${_driscord_git_dirty}")
            if(NOT _driscord_git_dirty)
                set(DRISCORD_VERSION_IS_TAGGED ON)
                if(NOT CMAKE_MATCH_2)
                    set(DRISCORD_VERSION_IS_RELEASE ON)
                endif()
            endif()
        elseif(_driscord_git_describe MATCHES
            "^v([0-9]+\\.[0-9]+\\.[0-9]+)(-[0-9A-Za-z.]+)?-([0-9]+)-g([0-9a-f]+)$")
            set(DRISCORD_VERSION_CORE "${CMAKE_MATCH_1}")
            set(DRISCORD_VERSION_DISPLAY
                "${CMAKE_MATCH_1}${CMAKE_MATCH_2}-dev.${CMAKE_MATCH_3}+g${CMAKE_MATCH_4}${_driscord_git_dirty}")
        elseif(_driscord_git_describe MATCHES "^([0-9a-f]+)$")
            set(DRISCORD_VERSION_DISPLAY
                "0.0.0+g${CMAKE_MATCH_1}${_driscord_git_dirty}")
        endif()
        unset(_driscord_git_dirty)
    endif()
endif()

unset(_driscord_git_describe)
unset(_driscord_git_result)
unset(_driscord_tag_result)
unset(_driscord_tag_commit)
unset(_driscord_head_commit)
unset(_driscord_release_prefix)
unset(_driscord_client_tag_pattern)
unset(_driscord_legacy_tag_args)
unset(_driscord_commit)
