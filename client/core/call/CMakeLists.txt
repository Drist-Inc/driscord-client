# Call state and presentation policies shared by native and browser backends.
# This target must not acquire a Qt, native media, or LiveKit SDK dependency.
add_library(driscord_call_model STATIC
    participant_key.cpp
    peer_sound.cpp
    pulse.cpp
    policy/session_calls.cpp
    policy/reconnect.cpp
    policy/focus.cpp
    policy/tile_controls.cpp
)
target_compile_features(driscord_call_model PUBLIC cxx_std_23)
target_include_directories(driscord_call_model PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_SOURCE_DIR}/../utils"
)
target_link_libraries(driscord_call_model PUBLIC
    driscord_api_gen
    driscord_shared
    hwvideo::hwvideo
    sysaudio::sysaudio
)

if(MSVC)
    target_compile_options(driscord_call_model PRIVATE /W4)
else()
    target_compile_options(driscord_call_model PRIVATE -Wall -Wextra -Wpedantic)
endif()
