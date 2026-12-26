# The client's REST and gateway module over the contract's generated types
# (shared/api, driscord_api_gen): the port the code that asks the API sends
# through generated service clients over shared/api/client.hpp, a token's expiry (tokens.*), the
# API's own rules for what the forms send (validation.hpp, text.hpp), our
# account (account/: the token pair, our User, renewal and revocation), the
# directory (directory/: our servers, the selected one's document, the
# users' cache by id), the voice rooms (presence/) and the gateway
# (gateway/: its socket port, GatewayPolicy and GatewayClient, which feeds
# the rest). No I/O of its own: it sends through api::Client and
# gateway::Socket, which the client implements on QNetworkAccessManager and
# QWebSocket. Included from client/ ("api/tokens.hpp",
# "api/account/session.hpp"); the call and media core (driscord_core) does
# not depend on it.
# The emoji messages::to_html draws as Twemoji pictures, a table generated
# from the client's emoji.tsv into the build tree (never committed). A target
# compiling messages/text.cpp elsewhere depends on driscord_emoji_table.
add_subdirectory(spaces)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(DRISCORD_EMOJI_TABLE "${CMAKE_BINARY_DIR}/generated/api/messages/emoji_table.hpp")
add_custom_command(
    OUTPUT "${DRISCORD_EMOJI_TABLE}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/scripts/gen_emoji_table.py"
            "${CMAKE_SOURCE_DIR}/client/resources/emoji/emoji.tsv" "${DRISCORD_EMOJI_TABLE}"
    DEPENDS
        "${CMAKE_SOURCE_DIR}/client/resources/emoji/emoji.tsv"
        "${PROJECT_SOURCE_DIR}/scripts/gen_emoji_table.py"
    COMMENT "Generating the emoji table from emoji.tsv"
    VERBATIM
)
add_custom_target(driscord_emoji_table DEPENDS "${DRISCORD_EMOJI_TABLE}")

add_library(driscord_api STATIC
    tokens.cpp
    validation.cpp
    directory/users.cpp
    account/session.cpp
    telemetry/uploader.cpp
    calls/calls.cpp
    calls/ringing.cpp
    soundboard/service.cpp
    directory/directory.cpp
    directory/invites.cpp
    directory/rights.cpp
    directory/user_cache.cpp
    gateway/client.cpp
    gateway/keepalive.cpp
    activities/protocol.cpp
    activities/service.cpp
    messages/discovery.cpp
    messages/downloads.cpp
    messages/history.cpp
    messages/messages.cpp
    messages/receipts.cpp
    messages/text.cpp
    messages/typing.cpp
    messages/uploads.cpp
    gifs/provider.cpp
    gifs/search.cpp
    presence/rooms.cpp
    spaces/session/presence.cpp
    spaces/session/resources.cpp
    spaces/session/resources.hpp
    spaces/session/rosters.cpp
    spaces/session/rosters.hpp
    spaces/session/save.cpp
    spaces/session/service.cpp
    spaces/session/service.hpp
    spaces/session/wire_changes.cpp
    spaces/session/wire_changes.hpp
    spaces/session/wire_document.cpp
    spaces/session/wire_document.hpp
)
add_dependencies(driscord_api driscord_emoji_table)
target_include_directories(driscord_api PUBLIC
    ${CMAKE_SOURCE_DIR}/client
)
target_link_libraries(driscord_api PUBLIC
    driscord_api_gen
    driscord_spaces
)
if(MSVC)
    target_compile_options(driscord_api PRIVATE /W4)
else()
    target_compile_options(driscord_api PRIVATE -Wall -Wextra -Wpedantic)
endif()
