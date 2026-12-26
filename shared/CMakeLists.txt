add_library(driscord_shared STATIC
    utils/log.cpp
    utils/timestamp.cpp
    utils/url.cpp
    utils/serial_worker.cpp
)
target_include_directories(driscord_shared PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
)

# The REST API's wire, without Qt and without I/O: what a request is
# (api/request.hpp) and what a reply means (api/retry.hpp). The generated
# types and request builders (driscord_api_gen) stand on it.
add_library(driscord_api_wire STATIC
    api/client.cpp
    api/request.cpp
    api/retry.cpp
    api/query.cpp
    api/gen_support.cpp
)
target_link_libraries(driscord_api_wire PUBLIC
    driscord_shared
)
target_link_libraries(driscord_api_wire PRIVATE
    reflectcpp::reflectcpp
)
if(MSVC)
    target_compile_options(driscord_api_wire PRIVATE /W4)
else()
    target_compile_options(driscord_api_wire PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The REST API's and the gateway's types, generated from docs/api by
# scripts/gen_api.py into the build tree (api/gen/, never committed) over
# api/gen_support.hpp: structs, enums, tagged unions, limits and request
# builders, read and written by reflect-cpp, which their headers show.
# Qt-free, built in every tree. The generator
# needs the build host's python3 with PyYAML; the cross toolchains find
# programs on the host.
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" -c "import yaml"
    RESULT_VARIABLE DRISCORD_PYYAML_MISSING
    OUTPUT_QUIET ERROR_QUIET
)
if(DRISCORD_PYYAML_MISSING)
    message(FATAL_ERROR
        "${Python3_EXECUTABLE} lacks PyYAML, which scripts/gen_api.py needs: "
        "pip install pyyaml (or the distro's python3-yaml)")
endif()
set(DRISCORD_API_GEN_ROOT "${CMAKE_BINARY_DIR}/generated")
set(DRISCORD_API_GEN_DIR "${DRISCORD_API_GEN_ROOT}/api/gen")
set(DRISCORD_API_GEN_OUTPUTS
    "${DRISCORD_API_GEN_DIR}/schemas.hpp"
    "${DRISCORD_API_GEN_DIR}/schemas.cpp"
    "${DRISCORD_API_GEN_DIR}/operations.hpp"
    "${DRISCORD_API_GEN_DIR}/operations.cpp"
)
file(GLOB_RECURSE DRISCORD_API_SCHEMAS CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/docs/api/*.yaml"
    "${PROJECT_SOURCE_DIR}/docs/definitions/*.yaml"
)
file(GLOB DRISCORD_CALL_SCHEMAS CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/docs/definitions/client/*.yaml"
)
foreach(schema IN LISTS DRISCORD_CALL_SCHEMAS)
    get_filename_component(name "${schema}" NAME_WE)
    list(APPEND DRISCORD_API_GEN_OUTPUTS "${DRISCORD_API_GEN_DIR}/${name}.hpp")
endforeach()

# The generator rewrites a file only when its text changes, and Ninja's
# restat then rebuilds only what an actual change reaches.
add_custom_command(
    OUTPUT ${DRISCORD_API_GEN_OUTPUTS}
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/gen_api.py"
            --cpp-out "${DRISCORD_API_GEN_DIR}"
    DEPENDS
        ${DRISCORD_API_SCHEMAS}
        "${PROJECT_SOURCE_DIR}/scripts/gen_api.py"
    COMMENT "Generating api/gen/ from docs/api"
    VERBATIM
)

add_library(driscord_api_gen STATIC
    ${DRISCORD_API_GEN_OUTPUTS}
)
target_include_directories(driscord_api_gen PUBLIC
    "${DRISCORD_API_GEN_ROOT}"
)
target_link_libraries(driscord_api_gen PUBLIC
    driscord_shared
    driscord_api_wire
    reflectcpp::reflectcpp
)
if(MSVC)
    target_compile_options(driscord_api_gen PRIVATE /W4)
else()
    target_compile_options(driscord_api_gen PRIVATE -Wall -Wextra -Wpedantic)
endif()
