# Endpoints and update channel compiled into the client, validated and
# written to generated/driscord/client_build_config.hpp.

set(DRISCORD_CLIENT_API_URL "http://localhost:9003" CACHE STRING
    "HTTP base URL compiled into the Driscord client")
set(DRISCORD_CLIENT_UPDATE_URL
    "https://updates.driscord.org/driscord" CACHE STRING
    "Base URL of the static update channel tree; empty disables the updater")
set(DRISCORD_CLIENT_UPDATE_CHANNEL "stable" CACHE STRING
    "Update channel compiled into the Driscord client")
set(DRISCORD_CLIENT_ENVIRONMENT "production" CACHE STRING
    "Client environment identity (production or testing)")
set_property(CACHE DRISCORD_CLIENT_ENVIRONMENT PROPERTY STRINGS production testing)

if(DRISCORD_CLIENT_ENVIRONMENT STREQUAL "production")
    set(DRISCORD_CLIENT_PROJECT "driscord")
    set(DRISCORD_CLIENT_WINDOWS_SETUP_PROJECT "driscord-windows-setup")
    set(DRISCORD_CLIENT_APP_NAME "Driscord")
    set(DRISCORD_CLIENT_ORGANIZATION "driscord")
    set(DRISCORD_CLIENT_STORAGE_NAME "driscord")
    set(DRISCORD_CLIENT_APPLICATION_ID "org.driscord.client")
    set(DRISCORD_CLIENT_INVITE_SCHEME "driscord")
    set(DRISCORD_CLIENT_MAC_BUNDLE "Driscord.app")
    set(DRISCORD_CLIENT_MAC_EXECUTABLE "Driscord.app/Contents/MacOS/driscord_client")
elseif(DRISCORD_CLIENT_ENVIRONMENT STREQUAL "testing")
    set(DRISCORD_CLIENT_PROJECT "driscord-testing")
    set(DRISCORD_CLIENT_WINDOWS_SETUP_PROJECT "driscord-testing-windows-setup")
    set(DRISCORD_CLIENT_APP_NAME "Driscord Testing")
    set(DRISCORD_CLIENT_ORGANIZATION "driscord-testing")
    set(DRISCORD_CLIENT_STORAGE_NAME "driscord-testing")
    set(DRISCORD_CLIENT_APPLICATION_ID "org.driscord.client.testing")
    set(DRISCORD_CLIENT_INVITE_SCHEME "driscord-testing")
    set(DRISCORD_CLIENT_MAC_BUNDLE "Driscord Testing.app")
    set(DRISCORD_CLIENT_MAC_EXECUTABLE "Driscord Testing.app/Contents/MacOS/driscord_client")
else()
    message(FATAL_ERROR "DRISCORD_CLIENT_ENVIRONMENT must be production or testing")
endif()

if(NOT DRISCORD_CLIENT_API_URL MATCHES "^https?://[^/]+")
    message(FATAL_ERROR
        "DRISCORD_CLIENT_API_URL must be an absolute http:// or https:// URL")
endif()
if(NOT DRISCORD_CLIENT_UPDATE_URL STREQUAL ""
    AND NOT DRISCORD_CLIENT_UPDATE_URL MATCHES "^https?://[^/]+")
    message(FATAL_ERROR
        "DRISCORD_CLIENT_UPDATE_URL must be empty or an absolute "
        "http:// or https:// URL")
endif()
if(NOT DRISCORD_CLIENT_UPDATE_CHANNEL MATCHES "^[a-z0-9-]+$")
    message(FATAL_ERROR
        "DRISCORD_CLIENT_UPDATE_CHANNEL must match [a-z0-9-]+")
endif()
foreach(_driscord_client_url IN ITEMS
        DRISCORD_CLIENT_API_URL
        DRISCORD_CLIENT_UPDATE_URL)
    if(${_driscord_client_url} MATCHES "[\\\"]")
        message(FATAL_ERROR
            "${_driscord_client_url} contains a character that is invalid in a URL")
    endif()
endforeach()
unset(_driscord_client_url)

string(REGEX REPLACE "/+$" "" DRISCORD_CLIENT_API_URL_VALUE
    "${DRISCORD_CLIENT_API_URL}")
string(REGEX REPLACE "/+$" "" DRISCORD_CLIENT_UPDATE_URL_VALUE
    "${DRISCORD_CLIENT_UPDATE_URL}")
configure_file(cmake/client_build_config.hpp.in
    "${CMAKE_BINARY_DIR}/generated/driscord/client_build_config.hpp" @ONLY)
message(STATUS
    "Driscord client API: "
    "${DRISCORD_CLIENT_API_URL_VALUE}; update channel: "
    "${DRISCORD_CLIENT_UPDATE_URL_VALUE}/${DRISCORD_CLIENT_UPDATE_CHANNEL}")
