# Keep the WAV sources in the repository and generate PCM arrays locally.
# The client needs neither an MP3 decoder nor runtime resource paths.
get_filename_component(_notification_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_notification_resources "${_notification_root}/client/resources/sounds")
set(_notification_header "${CMAKE_CURRENT_BINARY_DIR}/notification-sounds/notification_samples.hpp")
set(_notification_wavs)
foreach(name IN ITEMS call_ringing call_calling user_join user_leave stream_user_joined stream_user_left stream_started stream_ended
        mute unmute deafen undeafen message)
    list(APPEND _notification_wavs "${_notification_resources}/${name}.wav")
endforeach()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_custom_command(
    OUTPUT "${_notification_header}"
    COMMAND "${Python3_EXECUTABLE}" "${_notification_root}/scripts/embed_notification_sounds.py"
        --source "${_notification_resources}" --output "${_notification_header}"
    DEPENDS ${_notification_wavs} "${_notification_root}/scripts/embed_notification_sounds.py"
    COMMENT "Embedding notification sound samples"
    VERBATIM
)
add_library(driscord_notification STATIC
    "${_notification_root}/client/core/media/audio/playback/notification.cpp"
    "${_notification_header}"
)
target_include_directories(driscord_notification
    PUBLIC "${_notification_root}/client/core"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/notification-sounds"
)
include("${_notification_root}/cmake/deps/Sysaudio.cmake")
target_link_libraries(driscord_notification PUBLIC driscord_shared PRIVATE sysaudio::sysaudio)
if(MSVC)
    target_compile_options(driscord_notification PRIVATE /W4)
else()
    target_compile_options(driscord_notification PRIVATE -Wall -Wextra -Wpedantic)
endif()
