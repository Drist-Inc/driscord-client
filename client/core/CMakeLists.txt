# The client's Qt-free C++23 core: driscord_core (the call, its media and
# signaling), driscord_webrtc_backend (what touches Google WebRTC),
# driscord_update (the self-update) and driscord_blake2; the REST API is
# client/api's. What the server compiles too is shared/'s. QML enum meta-objects
# live on the Qt side in client/app/app/QmlEnums.{h,cpp}.
include(FetchContent)
include(${CMAKE_SOURCE_DIR}/cmake/deps/LiveKit.cmake)
if(ANDROID)
    # The NDK's legacy macro collides with LiveKit's ClientInfo::ANDROID enum.
    target_compile_options(driscord_livekit_protocol PUBLIC -UANDROID)
endif()
include(${CMAKE_SOURCE_DIR}/cmake/deps/NvCodecHeaders.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/NotificationSounds.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/deps/Denoisers.cmake)

set(HARDWARE_ENCODER_SOURCES
    media/video/codecs/hardware_encoder.cpp
    media/video/codecs/hwvideo_bridge.cpp
    media/video/codecs/nvenc_encoder.cpp
)
if(ANDROID)
    set(HARDWARE_ENCODER_SOURCES)
    set(HARDWARE_VIDEO_SOURCES)
    set(SCREEN_CAPTURE_SOURCE media/video/screen/android/capture.cpp)
elseif(APPLE)
    include(${CMAKE_SOURCE_DIR}/cmake/deps/FFmpegHeaders.cmake)
    set(HARDWARE_VIDEO_SOURCES
        media/video/codecs/platform_h264.cpp
        media/video/codecs/ffmpeg_decoder.cpp
        media/video/gpu/macos/cv_pixel_frame.cpp
    )
    set(SCREEN_CAPTURE_SOURCE media/video/screen/macos/capture.cpp)
elseif(WIN32)
    include(${CMAKE_SOURCE_DIR}/cmake/deps/FFmpegHeaders.cmake)
    set(SCREEN_CAPTURE_SOURCE media/video/screen/windows/capture.cpp)
    set(HARDWARE_VIDEO_SOURCES
        media/video/gpu/windows/d3d11_frame_buffer.cpp
        media/video/codecs/ffmpeg_decoder.cpp
        media/video/codecs/windows/mf_encoder.cpp
    )
elseif(UNIX)
    include(${CMAKE_SOURCE_DIR}/cmake/deps/FFmpegHeaders.cmake)
    set(HARDWARE_VIDEO_SOURCES
        media/video/codecs/platform_h264.cpp
        media/video/codecs/ffmpeg_decoder.cpp
        media/video/gpu/linux/cuda_frames.cpp
        media/video/gpu/linux/cuda_dmabuf_converter.cpp
        media/video/gpu/linux/vaapi_frames.cpp
        media/video/gpu/linux/vaapi_dmabuf_converter.cpp
        media/video/screen/linux/pipewire_gpu_capture.cpp
    )
    set(SCREEN_CAPTURE_SOURCE media/video/screen/linux/capture.cpp)
endif()
if(NOT ANDROID)
    list(APPEND HARDWARE_VIDEO_SOURCES media/video/codecs/decoder_recovery.cpp)
endif()
include(${CMAKE_SOURCE_DIR}/cmake/deps/HwVideo.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/deps/Dcapture.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/deps/Sysaudio.cmake)
add_subdirectory(call)

add_library(driscord_core STATIC
    call/controller.cpp
    call/detached_preview.cpp
    media/context.cpp
    media/preview_chunks.cpp
    call/session/previews.cpp
    call/session/session.cpp
    call/policy/adaptive_stream.cpp
    media/audio/controls.cpp
    media/video/screen/sharing.cpp
    media/video/screen/stats.cpp
    call/session/roster.cpp
    signaling/signal_client.cpp
)

# The pinned SDK disables APM debug dumps; AEC3's header requires its GN define.
set_source_files_properties(media/audio/microphone/echo_reference.cpp PROPERTIES
    COMPILE_DEFINITIONS WEBRTC_APM_DEBUG_DUMP=0)
add_library(driscord_webrtc_backend STATIC
    utils/delayed_worker.cpp
    media/audio/track_source.cpp
    media/audio/devices/selection_state.cpp
    media/audio/settings.cpp
    media/audio/voice_mode.cpp
    media/audio/microphone/test_state.cpp
    media/audio/microphone/voice_processing.cpp
    media/audio/devices/create_adm.cpp
    media/audio/devices/diagnostics.cpp
    media/audio/devices/selection.cpp
    media/audio/devices/sysaudio_adm.cpp
    media/audio/playback/sinks.cpp
    media/audio/playback/notification_mixer.cpp
    media/video/video_source.cpp
    media/video/camera/capture.cpp
    ${SCREEN_CAPTURE_SOURCE}
    ${HARDWARE_VIDEO_SOURCES}
    media/video/start_requests.cpp
    media/video/camera/mode.cpp
    media/video/screen/capture_hold.cpp
    media/video/screen/playout.cpp
    media/video/screen/sharing_state.cpp
    media/video/camera/state.cpp
    media/video/camera/video_source.cpp
    media/video/screen/video_source.cpp
    media/audio/denoisers/mode.cpp
    media/audio/denoisers/webrtc/stream.cpp
    media/audio/microphone/processor.cpp
    media/audio/microphone/echo_reference.cpp
    media/audio/microphone/test.cpp
    media/audio/pcm.cpp
    media/runtime.cpp
    media/peer_connection.cpp
    media/proxy_allocator.cpp
    media/proxy_tcp.cpp
    media/proxy_udp.cpp
    media/video/screen/capture.cpp
    media/video/screen/capture_preview.cpp
    media/video/screen/dcapture_bridge.cpp
    media/stats.cpp
    media/stats_parse.cpp
    media/video/sinks.cpp
    media/video/codecs/h264_bitstream.cpp
    media/video/codecs/hybrid_rtp.cpp
    media/video/codecs/codec_probe_cache.cpp
    media/video/codecs/hardware_encoding.cpp
    media/video/codecs/device_discovery.cpp
    ${HARDWARE_ENCODER_SOURCES}
    media/video/codecs/decoder_factory.cpp
    media/video/codecs/factory.cpp
    media/video/screen/capture_routes.cpp
    media/timing_stats.cpp
    media/bench/benchmark.cpp
)
target_include_directories(driscord_webrtc_backend PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(driscord_webrtc_backend PUBLIC driscord_api_gen hwvideo::hwvideo dcapture::dcapture sysaudio::sysaudio)
if(ANDROID)
    target_sources(driscord_webrtc_backend PRIVATE media/audio/devices/android.cpp)
    target_link_options(driscord_webrtc_backend INTERFACE "-Wl,--undefined=JNI_OnLoad")
endif()
if(WIN32)
    target_link_libraries(driscord_webrtc_backend PRIVATE
        mfplat mfuuid strmiids d3d11 dxgi ole32 runtimeobject pdh version driscord_ffmpeg_headers)
endif()
if(APPLE)
    target_link_libraries(driscord_webrtc_backend PRIVATE driscord_ffmpeg_headers
        "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo" "-framework CoreFoundation"
        "-framework Metal")
elseif(UNIX AND NOT ANDROID)
    target_link_libraries(driscord_webrtc_backend PRIVATE driscord_ffmpeg_headers ${CMAKE_DL_LIBS})
endif()
target_link_libraries(driscord_webrtc_backend PRIVATE
    driscord_notification
    driscord::google_webrtc
    driscord_denoisers
    driscord_nv_codec_headers
    hwvideo::tilecodec
    reflectcpp::reflectcpp
)
if(MSVC)
    target_compile_options(driscord_webrtc_backend PRIVATE /W4 /GR-)
else()
    target_compile_options(driscord_webrtc_backend PRIVATE
        -Wall -Wextra -Wpedantic -fno-rtti)
endif()

if(NOT ANDROID AND NOT IOS AND NOT EMSCRIPTEN)
    add_executable(driscord_codec_probe
        media/video/codecs/codec_probe_main.cpp
    )
    target_include_directories(driscord_codec_probe PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(driscord_codec_probe PRIVATE
        hwvideo::hwvideo
        reflectcpp::reflectcpp
    )
    if(WIN32)
        target_compile_definitions(driscord_codec_probe PRIVATE NOMINMAX)
        target_link_libraries(driscord_codec_probe PRIVATE
            mfplat mfuuid strmiids d3d11 dxgi ole32)
    elseif(APPLE)
        # Strip local and debug symbols before the linker signs the arm64 executable.
        target_link_options(driscord_codec_probe PRIVATE "$<$<CONFIG:Release>:LINKER:-S,-x>")
        target_link_libraries(driscord_codec_probe PRIVATE
            "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo" "-framework CoreFoundation"
            "-framework Metal")
    elseif(UNIX)
        target_link_libraries(driscord_codec_probe PRIVATE ${CMAKE_DL_LIBS})
    endif()
    if(MSVC)
        target_compile_options(driscord_codec_probe PRIVATE /W4 /GR-)
    else()
        target_compile_options(driscord_codec_probe PRIVATE
            -Wall -Wextra -Wpedantic -fno-rtti)
    endif()
    set_target_properties(driscord_codec_probe PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/client"
    )
endif()

target_sources(driscord_core PRIVATE
    media/livekit_client.cpp
    media/livekit_preview.cpp
    media/livekit_publish.cpp
    media/livekit_stats_log.cpp
    media/livekit_tracks.cpp)
target_link_libraries(driscord_core PRIVATE driscord::google_webrtc reflectcpp::reflectcpp)
if(NOT MSVC)
    set_source_files_properties(
        media/livekit_client.cpp
        media/livekit_preview.cpp
        media/livekit_publish.cpp
        media/livekit_stats_log.cpp
        media/livekit_tracks.cpp
        PROPERTIES COMPILE_OPTIONS -fno-rtti)
endif()

target_include_directories(driscord_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
)

# BLAKE2b, which minisign signs the hash of: the BLAKE2 authors' reference
# code, vendored verbatim (third_party/blake2/README.md), since BoringSSL has
# BLAKE2b-256 only.
add_library(driscord_blake2 STATIC
    ${CMAKE_SOURCE_DIR}/third_party/blake2/ref/blake2b-ref.c
)
target_include_directories(driscord_blake2 SYSTEM PUBLIC
    ${CMAKE_SOURCE_DIR}/third_party/blake2/ref
)

# Zero-host-import wasm32-none + wasm2c sandboxed image decoder (JPEG/PNG/GIF/BMP)
# for untrusted remote avatars, peer previews, video posters, and space resources.
add_library(driscord_sandboxed_image_decoder STATIC
    media/sandboxed_image_decoder.cpp
    media/sandboxed_image_decoder.hpp
)
target_include_directories(driscord_sandboxed_image_decoder PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(driscord_sandboxed_image_decoder PRIVATE
    wasm_image_decoder::wasm_image_decoder
    wasm_image_decoder::rt
)
if(MSVC)
    target_compile_options(driscord_sandboxed_image_decoder PRIVATE /W4)
    target_compile_definitions(driscord_sandboxed_image_decoder PRIVATE NOMINMAX)
else()
    target_compile_options(driscord_sandboxed_image_decoder PRIVATE -Wall -Wextra -Wpedantic)
endif()
target_link_libraries(driscord_core PUBLIC driscord_sandboxed_image_decoder)

# The self-update without Qt: versions, manifests and channels, minisign,
# the download's checks, the staged files and the install swap, and
# UpdatePolicy, the flow over them. Its crypto is the BoringSSL
# inside the WebRTC archive the client links anyway (Ed25519, SHA-256,
# base64), taken for its symbols alone ($<LINK_ONLY>, which keeps WebRTC's
# include directories and defines off its own sources only under CMP0131).
if(POLICY CMP0131)
    cmake_policy(SET CMP0131 NEW)
endif()
add_library(driscord_update STATIC
    update/download.cpp
    update/hash.cpp
    update/install_layout.cpp
    update/install_swap.cpp
    update/manifest.cpp
    update/minisign.cpp
    update/release_info.cpp
    update/policy.cpp
    update/recovery.cpp
    update/releases.cpp
    update/staging.cpp
    update/version.cpp
)
target_include_directories(driscord_update PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_BINARY_DIR}/generated
)
target_link_libraries(driscord_update PUBLIC driscord_shared)
if(BUILD_QT_CLIENT)
    target_compile_definitions(driscord_update PUBLIC DRISCORD_CLIENT_BUILD_CONFIG=1)
endif()
target_link_libraries(driscord_update PRIVATE
    driscord_blake2
    driscord::boringssl_headers
    $<LINK_ONLY:driscord::google_webrtc>
    reflectcpp::reflectcpp
)
if(MSVC)
    target_compile_options(driscord_update PRIVATE /W4)
else()
    target_compile_options(driscord_update PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_link_libraries(driscord_core PRIVATE driscord_webrtc_backend)
target_link_libraries(driscord_core PUBLIC
    driscord_call_model
    driscord_livekit_protocol
    driscord_api_gen
    driscord_shared
    hwvideo::hwvideo
    dcapture::dcapture
    fmt::fmt
)

if(APPLE)
    foreach(_driscord_mac_framework
            AppKit CoreAudio CoreFoundation CoreMedia Foundation ScreenCaptureKit)
        find_library(DRISCORD_${_driscord_mac_framework}_FRAMEWORK
            ${_driscord_mac_framework} REQUIRED)
        target_link_libraries(driscord_webrtc_backend PRIVATE
            ${DRISCORD_${_driscord_mac_framework}_FRAMEWORK})
    endforeach()
    unset(_driscord_mac_framework)
elseif(WIN32)
    target_link_libraries(driscord_webrtc_backend PRIVATE
        ole32 ksuser mmdevapi
    )
elseif(UNIX AND NOT ANDROID)
    find_library(PULSE_SIMPLE pulse-simple)
    find_library(PULSE pulse)
    if(PULSE_SIMPLE AND PULSE)
        target_link_libraries(driscord_webrtc_backend PRIVATE ${PULSE_SIMPLE} ${PULSE})
    else()
        message(WARNING "PulseAudio not found. System audio capture will be unavailable on Linux.")
    endif()
endif()

if(MSVC)
    target_compile_options(driscord_core PRIVATE /W4)
    target_compile_definitions(driscord_core PRIVATE
        _WIN32_WINNT=0x0A00
        NOMINMAX
    )
else()
    target_compile_options(driscord_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
