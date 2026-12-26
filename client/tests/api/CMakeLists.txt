set(TEST_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/client
    ${CMAKE_SOURCE_DIR}/shared
    ${CMAKE_SOURCE_DIR}/shared/utils
    ${CMAKE_SOURCE_DIR}/client/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/support
)

set(api_unit_labels LABELS unit api)
driscord_add_test(test_spaces_service LABELS unit spaces LIBS driscord_api)
driscord_add_test(test_spaces_resources LABELS unit spaces LIBS driscord_api)
driscord_add_test(test_api_retry ${api_unit_labels} LIBS driscord_api_wire)
driscord_add_test(test_api_gen ${api_unit_labels} LIBS driscord_api_gen)
driscord_add_test(test_telemetry ${api_unit_labels} LIBS driscord_api)
set(test_types ${CMAKE_CURRENT_BINARY_DIR}/test_types.hpp)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
file(GLOB test_types_schemas CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/docs/api/*.yaml ${CMAKE_SOURCE_DIR}/docs/definitions/*.yaml)
add_custom_command(OUTPUT ${test_types}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/support/gen_test_types.py ${test_types}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/support/gen_test_types.py
        ${CMAKE_CURRENT_SOURCE_DIR}/support/variants.yaml
        ${CMAKE_SOURCE_DIR}/scripts/gen_api.py ${test_types_schemas}
    VERBATIM)
target_sources(test_api_gen PRIVATE ${test_types})
target_include_directories(test_api_gen PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
driscord_add_test(test_api_validation ${api_unit_labels} LIBS driscord_api)
driscord_add_test(test_users LABELS unit directory LIBS driscord_api)
driscord_add_test(test_gif_search LABELS unit messages LIBS driscord_api)
driscord_add_test(test_message_text LABELS unit messages LIBS driscord_api)
driscord_add_test(test_activity_protocol LABELS unit activities LIBS driscord_api)
driscord_add_test(test_activity_service LABELS unit activities LIBS driscord_api)

if(BUILD_CORE)
    driscord_add_test(test_gateway_keepalive LABELS unit gateway LIBS driscord_api)
    driscord_add_test(test_api_tokens ${api_unit_labels} LIBS driscord_api)
    driscord_add_test(test_token_session LABELS unit account LIBS driscord_api)
    driscord_add_test(test_user_cache LABELS unit directory LIBS driscord_api)
    driscord_add_test(test_directory LABELS unit directory LIBS driscord_api)
    driscord_add_test(test_messages LABELS unit messages LIBS driscord_api)
    driscord_add_test(test_private_calls LABELS unit calls LIBS driscord_api)
    driscord_add_test(test_soundboard LABELS unit calls LIBS driscord_api fmt::fmt)
    driscord_add_test(test_presence_rooms LABELS unit gateway LIBS driscord_api)
    driscord_add_test(test_gateway_client LABELS unit gateway LIBS driscord_api)
endif()
