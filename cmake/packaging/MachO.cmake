# Mach-O inspection shared by DeployMacBundle.cmake (which builds the bundle's
# dependency closure) and VerifyPackageMacos.cmake (which re-checks it).

# Load commands pointing here are the operating system's, never shipped.
set(DRISCORD_MACHO_SYSTEM_REGEX "^/(System/Library|usr/lib)/")

function(driscord_macho_require_stripped otool binary)
    execute_process(
        COMMAND "${otool}" -arch arm64 -l "${binary}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "otool -l failed for ${binary}: ${error}")
    endif()
    if(output MATCHES "segname[ \t]+__DWARF" OR
            output MATCHES "nlocalsym[ \t]+[1-9][0-9]*")
        message(FATAL_ERROR "Debug or local symbols leaked into the package: ${binary}")
    endif()
endfunction()

# The install names <binary>'s arm64 slice loads, in load-command order.
function(driscord_macho_references otool binary out)
    execute_process(
        COMMAND "${otool}" -arch arm64 -L "${binary}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "otool -L failed for ${binary}: ${error}")
    endif()
    # The first line names the file itself; every following line is one
    # load command, "<path> (compatibility version ..., current version ...)".
    string(REGEX MATCHALL "\n[\t ]+[^\n]+ \\(compatibility version"
        lines "${output}")
    list(TRANSFORM lines REPLACE "^\n[\t ]+(.+) \\(compatibility version$" "\\1")
    # otool -L includes LC_ID_DYLIB, which names the image itself, not a dependency.
    execute_process(
        COMMAND "${otool}" -arch arm64 -D "${binary}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE identity
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "otool -D failed for ${binary}: ${error}")
    endif()
    string(REGEX MATCH "\n[^\n]+" identity "${identity}")
    string(STRIP "${identity}" identity)
    list(REMOVE_ITEM lines "${identity}")
    set(${out} "${lines}" PARENT_SCOPE)
endfunction()

# The architectures in <binary> as a list; fails when lipo cannot read it.
function(driscord_macho_archs lipo binary out)
    execute_process(
        COMMAND "${lipo}" -archs "${binary}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE archs
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "lipo -archs failed for ${binary}: ${error}")
    endif()
    separate_arguments(archs UNIX_COMMAND "${archs}")
    set(${out} "${archs}" PARENT_SCOPE)
endfunction()
