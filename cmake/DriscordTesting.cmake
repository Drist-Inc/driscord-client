include(FetchContent)

driscord_fetch(googletest 78c676fc63881529bf97bf9d45948d905a66833fbfa5318ea2cd7478cb98f399
    https://github.com/google/googletest/archive/refs/tags/v1.16.0.tar.gz)

set(BUILD_SHARED_LIBS OFF)
FetchContent_MakeAvailable(googletest)

if(MSVC)
    set(TEST_WARNING_FLAGS /W4)
else()
    set(TEST_WARNING_FLAGS -Wall -Wextra -Wpedantic)
endif()

# Under Wine (the Windows cross build) the first test to start would also pay
# for creating the WINEPREFIX: 20-30 s idle and more on a loaded runner, which
# blew the 30 s unit timeout of the first few tests while the rest passed. One
# setup test boots the prefix; every test requires it, and ctest adds it to any
# filtered run that needs it. It makes the prefix directory itself: Wine
# refuses to create one in a directory someone else owns, as the CI pod's HOME
# (an emptyDir owned by root) is, but takes an existing prefix that is ours.
# The server and its services outlive each test, with their output away from
# ctest's pipes: otherwise every test waits about 5 s for them to exit.
if(CMAKE_CROSSCOMPILING_EMULATOR MATCHES "wine")
    get_filename_component(wine_dir "${CMAKE_CROSSCOMPILING_EMULATOR}" DIRECTORY)
    add_test(NAME wine_prefix COMMAND sh -c
        "mkdir -p \"\${WINEPREFIX:-$HOME/.wine}\" && \"$1\" -p60 </dev/null >/dev/null 2>&1 && \"$0\" wineboot --init </dev/null >wineboot.log 2>&1 || { cat wineboot.log; exit 1; }"
        ${CMAKE_CROSSCOMPILING_EMULATOR} ${wine_dir}/wineserver)
    add_test(NAME wine_server_stop COMMAND ${wine_dir}/wineserver -k)
    set_tests_properties(wine_prefix PROPERTIES
        TIMEOUT 300 LABELS unit FIXTURES_SETUP wine_prefix)
    set_tests_properties(wine_server_stop PROPERTIES
        LABELS unit FIXTURES_CLEANUP wine_prefix)
endif()

# driscord_add_test(<name>
#     [SOURCES <file>...]          default unit/<name>.cpp
#     [LIBS <target>...]           linked after GTest::gtest_main
#     [LABELS <label>...]          default DEFAULT_LABELS, else unit
#     [TIMEOUT <seconds>]          default 30
#     [SHARDS <count>]             split independent GoogleTest cases across processes
#     [WINDOWS_SHARDS <count>]     split independent GoogleTest cases on Windows only
#     [COST <number>]              CTest scheduling priority (higher starts earlier)
#     [SKIP_REGULAR_EXPRESSION <regex>]
#     [COMPILE_OPTIONS <opt>...]
#     [COMPILE_DEFINITIONS <def>...]
#     [RUN_SERIAL])
function(driscord_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "RUN_SERIAL"
        "TIMEOUT;SHARDS;WINDOWS_SHARDS;COST;SKIP_REGULAR_EXPRESSION"
        "SOURCES;LIBS;LABELS;DEFAULT_LABELS;COMPILE_OPTIONS;COMPILE_DEFINITIONS")
    if(NOT arg_SOURCES)
        set(arg_SOURCES unit/${name}.cpp)
    endif()
    if(NOT arg_LABELS)
        set(arg_LABELS ${arg_DEFAULT_LABELS})
    endif()
    if(NOT arg_LABELS)
        set(arg_LABELS unit)
    endif()
    if(NOT arg_TIMEOUT)
        set(arg_TIMEOUT 30)
    endif()
    add_executable(${name} ${arg_SOURCES})
    target_include_directories(${name} PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_options(${name} PRIVATE
        ${TEST_WARNING_FLAGS} ${arg_COMPILE_OPTIONS})
    target_compile_definitions(${name} PRIVATE ${arg_COMPILE_DEFINITIONS})
    target_link_libraries(${name} PRIVATE GTest::gtest_main driscord_shared ${arg_LIBS})
    set(shard_count 0)
    if(arg_SHARDS GREATER 1)
        set(shard_count ${arg_SHARDS})
    elseif(WIN32 AND arg_WINDOWS_SHARDS GREATER 1)
        set(shard_count ${arg_WINDOWS_SHARDS})
    endif()
    if(shard_count GREATER 1)
        set(tests)
        math(EXPR last "${shard_count} - 1")
        foreach(index RANGE ${last})
            set(shard "${name}.${index}")
            add_test(NAME ${shard} COMMAND ${name})
            set_tests_properties(${shard} PROPERTIES
                ENVIRONMENT "GTEST_TOTAL_SHARDS=${shard_count};GTEST_SHARD_INDEX=${index}"
                FAIL_REGULAR_EXPRESSION "Running 0 tests")
            list(APPEND tests ${shard})
        endforeach()
    else()
        add_test(NAME ${name} COMMAND ${name})
        set(tests ${name})
    endif()
    set_tests_properties(${tests} PROPERTIES TIMEOUT ${arg_TIMEOUT} LABELS "${arg_LABELS}")
    if(DEFINED arg_COST)
        set_tests_properties(${tests} PROPERTIES COST ${arg_COST})
    endif()
    if(DEFINED arg_SKIP_REGULAR_EXPRESSION)
        set_tests_properties(${tests} PROPERTIES SKIP_REGULAR_EXPRESSION "${arg_SKIP_REGULAR_EXPRESSION}")
    endif()
    if(CMAKE_CROSSCOMPILING_EMULATOR MATCHES "wine")
        set_tests_properties(${tests} PROPERTIES FIXTURES_REQUIRED wine_prefix)
    endif()
    if(arg_RUN_SERIAL)
        set_tests_properties(${tests} PROPERTIES RUN_SERIAL TRUE)
    endif()
endfunction()

