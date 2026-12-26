# Helpers shared by the package gates (VerifyPackage*.cmake) and the AppImage
# assembler. They run as CPack pre-build/External scripts, i.e. in script mode
# under CMake's minimum policy floor, hence the explicit policy version.

cmake_policy(VERSION 3.25)

include("${CMAKE_CURRENT_LIST_DIR}/QtPrune.cmake")

# Fails unless every named variable is defined and non-empty.
function(driscord_require_variables context)
    foreach(variable IN LISTS ARGN)
        if(NOT DEFINED ${variable} OR "${${variable}}" STREQUAL "")
            message(FATAL_ERROR "${variable} is unavailable in the ${context}")
        endif()
    endforeach()
endfunction()

# Finds <relative> directly below <root> or one directory down (CPack stages
# into <root>/<package name>/ when the top-level directory is on) and fails
# unless exactly one match exists.
function(driscord_find_staged_file out root relative description)
    file(GLOB_RECURSE matches LIST_DIRECTORIES FALSE
        "${root}/*/${relative}" "${root}/${relative}")
    list(REMOVE_DUPLICATES matches)
    list(LENGTH matches count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR
            "Expected exactly one staged ${description}, found ${count} "
            "below ${root}")
    endif()
    set(${out} "${matches}" PARENT_SCOPE)
endfunction()

# <display> prefixes the relative path in the error message.
function(driscord_require_paths root display)
    foreach(relative IN LISTS ARGN)
        if(NOT EXISTS "${root}/${relative}")
            message(FATAL_ERROR
                "Required runtime artifact is missing: ${display}${relative}")
        endif()
    endforeach()
endfunction()

function(driscord_forbid_paths root display)
    foreach(relative IN LISTS ARGN)
        if(EXISTS "${root}/${relative}")
            message(FATAL_ERROR
                "Forbidden artifact in Runtime component: ${display}${relative}")
        endif()
    endforeach()
endfunction()

# Fails when any file or directory below <root> matches <regex>. GLOB_RECURSE
# with LIST_DIRECTORIES also returns every directory it walked, so leftovers
# such as *.dSYM bundles or Headers/ are picked out by name afterwards.
function(driscord_forbid_leftovers root regex what)
    file(GLOB_RECURSE leftovers LIST_DIRECTORIES TRUE "${root}/*")
    list(FILTER leftovers INCLUDE REGEX "${regex}")
    if(leftovers)
        message(FATAL_ERROR "${what} leaked into the package: ${leftovers}")
    endif()
endfunction()

# driscord_run_checked(<out> <what> <command> [<arg>...]): runs the command,
# fails with <what> and its stderr on a non-zero exit, returns stdout.
function(driscord_run_checked out what)
    execute_process(
        COMMAND ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${what} failed: ${output}${error}")
    endif()
    set(${out} "${output}" PARENT_SCOPE)
endfunction()

# Runs `<executable> --version` and fails unless it prints a Driscord version.
function(driscord_probe_version out executable what)
    execute_process(
        COMMAND "${executable}" --version
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT result EQUAL 0
            OR NOT output MATCHES
                "^Driscord [0-9]+\\.[0-9]+\\.[0-9]+([+.-][0-9A-Za-z.+-]+)?$")
        message(FATAL_ERROR "${what} failed its version probe: ${output}${error}")
    endif()
    set(${out} "${output}" PARENT_SCOPE)
endfunction()
