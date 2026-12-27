driscord_add_test(test_timing_stats LABELS unit media LIBS driscord_shared
    SOURCES unit/test_timing_stats.cpp ${CMAKE_SOURCE_DIR}/client/core/media/timing_stats.cpp)
target_include_directories(test_timing_stats PRIVATE ${CMAKE_SOURCE_DIR}/client/core)

driscord_add_test(test_timestamp LABELS unit LIBS driscord_shared
    SOURCES unit/test_timestamp.cpp)

set(TEST_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}/client/core
    ${CMAKE_SOURCE_DIR}/client/core/utils
    ${CMAKE_SOURCE_DIR}/shared
    ${CMAKE_SOURCE_DIR}/shared/utils
    ${CMAKE_CURRENT_SOURCE_DIR}/support
    $<TARGET_PROPERTY:sysaudio::sysaudio,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:hwvideo::hwvideo,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:dcapture::dcapture,INTERFACE_INCLUDE_DIRECTORIES>
)

driscord_add_test(test_delayed_worker LIBS driscord_shared
    SOURCES unit/test_delayed_worker.cpp ${CMAKE_SOURCE_DIR}/client/core/utils/delayed_worker.cpp)

driscord_add_test(test_preview_chunks LABELS unit media
    SOURCES unit/test_preview_chunks.cpp ${CMAKE_SOURCE_DIR}/client/core/media/preview_chunks.cpp)

driscord_add_test(test_screen_sharing LABELS unit media LIBS hwvideo::hwvideo sysaudio::sysaudio
    SOURCES unit/test_screen_sharing.cpp
        ${CMAKE_SOURCE_DIR}/client/core/media/video/screen/sharing.cpp
        ${CMAKE_SOURCE_DIR}/client/core/media/video/screen/sharing_state.cpp
        ${CMAKE_SOURCE_DIR}/client/core/media/video/start_requests.cpp
        ${CMAKE_SOURCE_DIR}/client/core/utils/delayed_worker.cpp)
driscord_add_test(test_own_voice LIBS driscord_shared driscord_api_gen
    SOURCES unit/test_own_voice.cpp ${CMAKE_SOURCE_DIR}/client/core/media/audio/voice_mode.cpp)
driscord_add_test(test_call_policy LIBS driscord_shared driscord_api_gen
    SOURCES unit/test_call_policy.cpp
        ${CMAKE_SOURCE_DIR}/client/core/call/policy/reconnect.cpp)
driscord_add_test(test_call_rules LIBS driscord_shared driscord_api_gen hwvideo::hwvideo
    SOURCES unit/test_rtt_history.cpp
        ${CMAKE_SOURCE_DIR}/client/core/call/pulse.cpp
        ${CMAKE_SOURCE_DIR}/client/core/call/peer_sound.cpp)

driscord_add_test(test_session_calls LIBS driscord_shared driscord_api_gen hwvideo::hwvideo
    SOURCES unit/test_session_calls.cpp
        ${CMAKE_SOURCE_DIR}/client/core/call/policy/session_calls.cpp
        ${CMAKE_SOURCE_DIR}/client/core/call/peer_sound.cpp)

driscord_add_test(test_notification LABELS unit media LIBS driscord_notification
    COMPILE_DEFINITIONS DRISCORD_NOTIFICATION_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/client/resources/sounds")

foreach(target IN ITEMS test_call_rules test_session_calls)
    target_sources(${target} PRIVATE ${CMAKE_SOURCE_DIR}/client/core/call/participant_key.cpp)
endforeach()

if(BUILD_CORE)
    driscord_add_test(test_microphone_test_state LIBS driscord_shared driscord_api_gen
        SOURCES unit/test_microphone_test_state.cpp ${CMAKE_SOURCE_DIR}/client/core/media/audio/microphone/test_state.cpp)
    driscord_add_test(test_audio_diagnostics LABELS unit media LIBS driscord_shared
        SOURCES unit/test_audio_diagnostics.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/audio/devices/diagnostics.cpp)
    if(WIN32)
        target_link_libraries(test_audio_diagnostics PRIVATE ole32 mmdevapi)
    endif()
    driscord_add_test(test_audio_settings LIBS driscord_shared driscord_api_gen
        SOURCES unit/test_audio_settings.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/audio/settings.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/audio/devices/selection_state.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/audio/microphone/voice_processing.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/audio/denoisers/mode.cpp)
    driscord_add_test(test_focus LIBS driscord_shared driscord_api_gen hwvideo::hwvideo
        SOURCES unit/test_focus.cpp
            ${CMAKE_SOURCE_DIR}/client/core/call/policy/focus.cpp)
    driscord_add_test(test_tile_controls LIBS driscord_shared driscord_api_gen hwvideo::hwvideo
        SOURCES unit/test_tile_controls.cpp
            ${CMAKE_SOURCE_DIR}/client/core/call/policy/tile_controls.cpp)

    # Under Wine, GPU integration tests dynamically load the FFmpeg DLLs if
    # DRISCORD_FFMPEG_LIB_DIR or DRISCORD_QT_WIN_ROOT provides them, and the
    # Windows installer smoke test reuses driscord_wine_icuuc (icuuc.dll) from
    # this build tree.
    if(WIN32)
        set(_driscord_test_dlls)
        set(_driscord_win_ffmpeg_dir "${DRISCORD_FFMPEG_LIB_DIR}")
        if(_driscord_win_ffmpeg_dir STREQUAL "" AND NOT "$ENV{DRISCORD_FFMPEG_LIB_DIR}" STREQUAL "")
            set(_driscord_win_ffmpeg_dir "$ENV{DRISCORD_FFMPEG_LIB_DIR}")
        endif()
        if(_driscord_win_ffmpeg_dir STREQUAL "" AND NOT "$ENV{DRISCORD_QT_WIN_ROOT}" STREQUAL "")
            set(_driscord_win_ffmpeg_dir "$ENV{DRISCORD_QT_WIN_ROOT}/bin")
        endif()
        if(NOT _driscord_win_ffmpeg_dir STREQUAL "")
            file(TO_CMAKE_PATH "${_driscord_win_ffmpeg_dir}" _driscord_win_ffmpeg_bin)
            foreach(_driscord_ffmpeg_dll IN ITEMS avcodec-61.dll avutil-59.dll swresample-5.dll)
                if(EXISTS "${_driscord_win_ffmpeg_bin}/${_driscord_ffmpeg_dll}")
                    list(APPEND _driscord_test_dlls "${_driscord_win_ffmpeg_bin}/${_driscord_ffmpeg_dll}")
                endif()
            endforeach()
        endif()
        if(NOT "$ENV{DRISCORD_MSVC_REDIST_DIR}" STREQUAL "")
            file(TO_CMAKE_PATH "$ENV{DRISCORD_MSVC_REDIST_DIR}" _driscord_redist_dir)
            file(GLOB _driscord_redist_dlls "${_driscord_redist_dir}/*.dll")
            list(APPEND _driscord_test_dlls ${_driscord_redist_dlls})
        endif()
        if(_driscord_test_dlls)
            add_custom_target(driscord_test_runtime_dlls ALL
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${_driscord_test_dlls} ${CMAKE_CURRENT_BINARY_DIR}
                VERBATIM)
        else()
            add_custom_target(driscord_test_runtime_dlls ALL)
        endif()
    endif()

    if(WIN32 AND CMAKE_CROSSCOMPILING_EMULATOR MATCHES "wine")
        add_library(driscord_wine_icuuc SHARED wine/icuuc_stub.c)
        set_target_properties(driscord_wine_icuuc PROPERTIES
            OUTPUT_NAME icuuc
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
        add_dependencies(driscord_test_runtime_dlls driscord_wine_icuuc)
    endif()

    add_library(driscord_test_media_support STATIC
        support/frame_marker.cpp
        support/video_quality.cpp
        support/screen_content.cpp
        support/audio_probe.cpp
        support/media_dump.cpp
        support/paced_feed.cpp)
    target_link_libraries(driscord_test_media_support PUBLIC driscord_webrtc_backend)
    target_include_directories(driscord_test_media_support PUBLIC
        ${TEST_INCLUDE_DIRS})
    target_compile_options(driscord_test_media_support PRIVATE
        ${TEST_WARNING_FLAGS})
    target_include_directories(driscord_test_media_support SYSTEM PRIVATE
        $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(driscord_test_media_support PRIVATE
        $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_COMPILE_DEFINITIONS>)

    add_library(driscord_test_livekit_support STATIC
        support/livekit_server.cpp
        support/livekit_heard.cpp
        support/test_jpeg.cpp
        support/test_signaling_socket.cpp)
    target_link_libraries(driscord_test_livekit_support PUBLIC
        driscord_core driscord_test_media_support)
    target_link_libraries(driscord_test_livekit_support PRIVATE
        driscord::boringssl_headers $<LINK_ONLY:driscord::google_webrtc>)
    if(WIN32)
        target_link_libraries(driscord_test_livekit_support PUBLIC ws2_32)
    endif()
    target_compile_options(driscord_test_livekit_support PRIVATE
        ${TEST_WARNING_FLAGS})

    driscord_add_test(test_participant_roster LABELS unit LIBS driscord_core)
    driscord_add_test(test_adaptive_stream LABELS unit LIBS driscord_core)
    driscord_add_test(test_call_session LABELS unit TIMEOUT 60 WINDOWS_SHARDS 2 LIBS driscord_core)
    driscord_add_test(test_audio_controls LABELS unit media WINDOWS_SHARDS 2 LIBS driscord_core)
    driscord_add_test(test_signal_client LABELS unit signaling
        LIBS driscord_core)
    driscord_add_test(test_signaling_socket LABELS unit signaling
        LIBS driscord_test_livekit_support driscord::boringssl_headers $<LINK_ONLY:driscord::google_webrtc>)
    driscord_add_test(test_call_proxy LABELS unit media
        SOURCES unit/test_proxy_tcp.cpp unit/test_proxy_udp.cpp
        LIBS driscord_core driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_livekit_media LABELS unit media WINDOWS_SHARDS 2 COST 20
        SOURCES unit/test_livekit_media.cpp support/environment.cpp
        LIBS driscord_core driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    # Each case launches its own livekit-server on ephemeral ports in a unique
    # temp directory (~0.5 CPU core average), so 3 shards run cleanly in parallel.
    driscord_add_test(test_livekit_integration LABELS integration media SHARDS 3 COST 100 TIMEOUT 300
        SKIP_REGULAR_EXPRESSION "Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8"
        SOURCES integration/test_livekit_media.cpp
        LIBS driscord_test_livekit_support driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_livekit_soak LABELS media soak RUN_SERIAL TIMEOUT 14400
        SOURCES integration/test_livekit_soak.cpp integration/soak_runner.cpp support/soak_metrics.cpp
        LIBS driscord_test_livekit_support
        COMPILE_DEFINITIONS DRISCORD_SOAK_REPORT_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(test_livekit_soak PROPERTIES
        SKIP_REGULAR_EXPRESSION "Set DRISCORD_RUN_SOAK_TESTS=1|Set DRISCORD_SOAK_URL or DRISCORD_LIVEKIT_SERVER")

    # The self-update without Qt (driscord_update); the unit label puts them
    # in the Windows tier under Wine as well.
    set(update_unit_labels LABELS unit update)
    set(update_fixtures
        DRISCORD_UPDATE_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/update")
    driscord_add_test(test_update_manifest ${update_unit_labels}
        LIBS driscord_update
        COMPILE_DEFINITIONS ${update_fixtures})
    driscord_add_test(test_update_releases ${update_unit_labels}
        LIBS driscord_update)
    driscord_add_test(test_update_hash ${update_unit_labels}
        LIBS driscord_update)
    driscord_add_test(test_minisign ${update_unit_labels}
        LIBS driscord_update driscord::boringssl_headers
            $<LINK_ONLY:driscord::google_webrtc>
        COMPILE_DEFINITIONS ${update_fixtures})
    driscord_add_test(test_install_swap ${update_unit_labels} TIMEOUT 120
        LIBS driscord_update)
    driscord_add_test(test_update_staging ${update_unit_labels}
        LIBS driscord_update)
    driscord_add_test(test_update_policy ${update_unit_labels}
        LIBS driscord_update driscord::boringssl_headers
            $<LINK_ONLY:driscord::google_webrtc>)

    set(media_unit_labels LABELS unit media)
    driscord_add_test(test_hardware_encoder ${media_unit_labels} TIMEOUT 60 WINDOWS_SHARDS 2
        LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    if(NOT WIN32)
        driscord_add_test(test_nvenc ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers driscord_ffmpeg_headers
            COMPILE_OPTIONS -fno-rtti)
    endif()
    driscord_add_test(test_nvenc_gpu LABELS integration media gpu RUN_SERIAL TIMEOUT 180
        SOURCES integration/test_nvenc_gpu.cpp
        LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers driscord_ffmpeg_headers
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    set_tests_properties(test_nvenc_gpu PROPERTIES SKIP_REGULAR_EXPRESSION "NVENC GPU unavailable:")
    # Media Foundation, VA-API and VideoToolbox live in the same binary. Without
    # an NVIDIA GPU the NVENC cases print their skip marker, which would report
    # this one as skipped whatever it found.
    add_test(NAME test_platform_h264_gpu COMMAND test_nvenc_gpu --gtest_filter=HardwareH264Gpu.*)
    set_tests_properties(test_platform_h264_gpu PROPERTIES
        TIMEOUT 180 LABELS "integration;media;gpu" RUN_SERIAL TRUE
        SKIP_REGULAR_EXPRESSION "Platform H.264 encoder unavailable:")
    if(CMAKE_CROSSCOMPILING_EMULATOR MATCHES "wine")
        set_tests_properties(test_platform_h264_gpu PROPERTIES FIXTURES_REQUIRED wine_prefix)
    endif()
    if(WIN32)
        driscord_add_test(test_d3d11va_gpu LABELS integration media gpu RUN_SERIAL TIMEOUT 180
            SOURCES integration/test_d3d11va_gpu.cpp support/decode_test_frames.cpp
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers driscord_nv_codec_headers
                d3d11 dxgi
            COMPILE_OPTIONS /GR-)
        set_tests_properties(test_d3d11va_gpu PROPERTIES SKIP_REGULAR_EXPRESSION "D3D11VA GPU unavailable:")
        add_dependencies(test_d3d11va_gpu driscord_test_runtime_dlls)
        # Each capture scenario needs a fresh COM state and exclusive use of the desktop.
        driscord_add_test(test_window_capture_windows LABELS integration media RUN_SERIAL WINDOWS_SHARDS 2 TIMEOUT 90
            SOURCES integration/test_window_capture_windows.cpp
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers
            COMPILE_OPTIONS /GR-)
        add_dependencies(test_window_capture_windows driscord_test_runtime_dlls)
    elseif(APPLE)
        set_source_files_properties(integration/test_videotoolbox_gpu.mm PROPERTIES
            LANGUAGE CXX
            COMPILE_FLAGS "-x objective-c++")
        driscord_add_test(test_videotoolbox_gpu LABELS integration media gpu RUN_SERIAL TIMEOUT 180
            SOURCES integration/test_videotoolbox_gpu.mm support/decode_test_frames.cpp
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers
                "-framework Metal" "-framework CoreVideo" "-framework VideoToolbox" "-framework CoreFoundation"
            COMPILE_OPTIONS -fno-rtti)
        set_tests_properties(test_videotoolbox_gpu PROPERTIES SKIP_REGULAR_EXPRESSION "VideoToolbox GPU unavailable:")
        set(_driscord_mac_ffmpeg_dir "${DRISCORD_FFMPEG_LIB_DIR}")
        if(_driscord_mac_ffmpeg_dir STREQUAL "" AND NOT "$ENV{DRISCORD_FFMPEG_LIB_DIR}" STREQUAL "")
            set(_driscord_mac_ffmpeg_dir "$ENV{DRISCORD_FFMPEG_LIB_DIR}")
        endif()
        if(_driscord_mac_ffmpeg_dir STREQUAL "")
            set(_driscord_mac_prefixes ${CMAKE_PREFIX_PATH})
            if(NOT "$ENV{DRISCORD_QT_MAC_ROOT}" STREQUAL "")
                list(APPEND _driscord_mac_prefixes "$ENV{DRISCORD_QT_MAC_ROOT}")
            endif()
            foreach(_driscord_prefix IN LISTS _driscord_mac_prefixes)
                if(EXISTS "${_driscord_prefix}/lib/libavcodec.61.dylib" AND EXISTS "${_driscord_prefix}/lib/libavutil.59.dylib")
                    set(_driscord_mac_ffmpeg_dir "${_driscord_prefix}/lib")
                    break()
                endif()
            endforeach()
        endif()
        if(NOT _driscord_mac_ffmpeg_dir STREQUAL "" AND EXISTS "${_driscord_mac_ffmpeg_dir}/libavcodec.61.dylib")
            set_property(TARGET test_videotoolbox_gpu test_nvenc_gpu APPEND PROPERTY BUILD_RPATH "${_driscord_mac_ffmpeg_dir}")
        endif()
        driscord_add_test(test_cv_pixel_frame_mac ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc "-framework CoreVideo" "-framework CoreFoundation"
            COMPILE_OPTIONS -fno-rtti)
    else()
        driscord_add_test(test_vaapi_encoder ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers
            COMPILE_OPTIONS -fno-rtti)
        driscord_add_test(test_ffmpeg_gpu_linux LABELS integration media gpu RUN_SERIAL TIMEOUT 180
            SOURCES integration/test_ffmpeg_gpu_linux.cpp support/decode_test_frames.cpp
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers driscord_nv_codec_headers
                ${CMAKE_DL_LIBS}
            COMPILE_OPTIONS -fno-rtti)
        set_tests_properties(test_ffmpeg_gpu_linux PROPERTIES SKIP_REGULAR_EXPRESSION "Linux GPU decode unavailable:")
        set(_driscord_linux_ffmpeg_dir "${DRISCORD_FFMPEG_LIB_DIR}")
        if(_driscord_linux_ffmpeg_dir STREQUAL "" AND NOT "$ENV{DRISCORD_FFMPEG_LIB_DIR}" STREQUAL "")
            set(_driscord_linux_ffmpeg_dir "$ENV{DRISCORD_FFMPEG_LIB_DIR}")
        endif()
        if(_driscord_linux_ffmpeg_dir STREQUAL "")
            set(_driscord_linux_prefixes ${CMAKE_PREFIX_PATH})
            if(NOT "$ENV{CMAKE_PREFIX_PATH}" STREQUAL "")
                string(REPLACE ":" ";" _driscord_env_prefixes "$ENV{CMAKE_PREFIX_PATH}")
                list(APPEND _driscord_linux_prefixes ${_driscord_env_prefixes})
            endif()
            foreach(_driscord_prefix IN LISTS _driscord_linux_prefixes)
                if(EXISTS "${_driscord_prefix}/lib/libavcodec.so.61" AND EXISTS "${_driscord_prefix}/lib/libavutil.so.59")
                    set(_driscord_linux_ffmpeg_dir "${_driscord_prefix}/lib")
                    break()
                endif()
            endforeach()
        endif()
        if(NOT _driscord_linux_ffmpeg_dir STREQUAL "" AND EXISTS "${_driscord_linux_ffmpeg_dir}/libavcodec.so.61")
            set_property(TARGET test_ffmpeg_gpu_linux test_nvenc_gpu APPEND PROPERTY BUILD_RPATH "${_driscord_linux_ffmpeg_dir}")
        endif()
        driscord_add_test(test_gl_frame_import ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers driscord_nv_codec_headers
            COMPILE_OPTIONS -fno-rtti)
        driscord_add_test(test_pipewire_gpu_capture ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc
            COMPILE_OPTIONS -fno-rtti)
        driscord_add_test(test_cuda_frames ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers driscord_nv_codec_headers
            COMPILE_OPTIONS -fno-rtti)
        driscord_add_test(test_vaapi_frames ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers driscord_nv_codec_headers
            COMPILE_OPTIONS -fno-rtti)
        find_package(OpenGL REQUIRED COMPONENTS EGL)
        driscord_add_test(test_screen_gpu_linux LABELS integration media gpu RUN_SERIAL TIMEOUT 180
            SOURCES integration/test_screen_gpu_linux.cpp integration/test_screen_capture_linux.cpp
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers driscord_nv_codec_headers
                OpenGL::EGL OpenGL::GL ${CMAKE_DL_LIBS}
            COMPILE_OPTIONS -fno-rtti)
        set_tests_properties(test_screen_gpu_linux PROPERTIES SKIP_REGULAR_EXPRESSION "Linux GPU capture unavailable:")
    endif()
    driscord_add_test(test_adapter_choice ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    if(WIN32)
        driscord_add_test(test_hardware_windows ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers
            COMPILE_OPTIONS /GR-)
    endif()
    driscord_add_test(test_h264_codecs ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_decoder_factory ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    if(TARGET driscord_codec_probe)
        add_executable(driscord_codec_probe_mock support/codec_probe_mock.cpp)
        target_compile_options(driscord_codec_probe_mock PRIVATE ${TEST_WARNING_FLAGS})
        driscord_add_test(test_codec_probe_cache ${media_unit_labels}
            LIBS driscord_webrtc_backend driscord::google_webrtc driscord_nv_codec_headers
            COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>
            COMPILE_DEFINITIONS
                DRISCORD_CODEC_PROBE_TEST_BIN="$<TARGET_FILE:driscord_codec_probe>"
                DRISCORD_CODEC_PROBE_MOCK_BIN="$<TARGET_FILE:driscord_codec_probe_mock>")
        add_dependencies(test_codec_probe_cache driscord_codec_probe driscord_codec_probe_mock)
    endif()
    driscord_add_test(test_ffmpeg_decoder ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc driscord_ffmpeg_headers
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_media_metrics ${media_unit_labels} LIBS hwvideo::hwvideo
        SOURCES unit/test_media_metrics.cpp unit/test_soak_metrics.cpp unit/test_voice_call_stats.cpp
            support/environment.cpp support/soak_metrics.cpp ${CMAKE_SOURCE_DIR}/client/core/media/stats.cpp)
    driscord_add_test(test_screen_stats ${media_unit_labels}
        LIBS driscord_core)
    driscord_add_test(test_screen_playout ${media_unit_labels}
        LIBS driscord_webrtc_backend)
    driscord_add_test(test_stats_parse ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_frame_marker ${media_unit_labels}
        LIBS driscord_test_media_support driscord::google_webrtc)
    driscord_add_test(test_video_quality_accumulator ${media_unit_labels}
        LIBS driscord_test_media_support driscord::google_webrtc)
    driscord_add_test(test_chirp_detector ${media_unit_labels}
        LIBS driscord_test_media_support)
    # Opens the host's audio devices: a sound server that stops answering costs each
    # runtime a few 5 s PulseAudio waits before the dummy device takes over.
    driscord_add_test(test_webrtc_runtime ${media_unit_labels} TIMEOUT 120
        LIBS driscord_webrtc_backend)
    driscord_add_test(test_audio_format ${media_unit_labels}
        LIBS driscord_webrtc_backend)
    driscord_add_test(test_capture_state ${media_unit_labels}
        LIBS hwvideo::hwvideo dcapture::dcapture
        SOURCES unit/test_capture_hold.cpp unit/test_frame_geometry.cpp unit/test_sharing_state.cpp
            unit/test_start_requests.cpp unit/test_camera_mode.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/video/screen/capture_hold.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/video/screen/capture_routes.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/video/screen/sharing_state.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/video/start_requests.cpp
            ${CMAKE_SOURCE_DIR}/client/core/media/video/camera/mode.cpp)
    driscord_add_test(test_dcapture_bridge ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_camera_state ${media_unit_labels}
        LIBS driscord_webrtc_backend)
    driscord_add_test(test_camera_video_source ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)

    # Linux-only benchmark harness (uses CLOCK_PROCESS_CPUTIME_ID and glibc malloc interposition).
    if(UNIX AND NOT APPLE)
        add_executable(benchmark_video_core benchmark_video_core.cpp)
        target_include_directories(benchmark_video_core PRIVATE ${TEST_INCLUDE_DIRS})
        target_include_directories(benchmark_video_core SYSTEM PRIVATE
            $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(benchmark_video_core PRIVATE
            $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_COMPILE_DEFINITIONS>)
        target_compile_options(benchmark_video_core PRIVATE ${TEST_WARNING_FLAGS} $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
        target_link_libraries(benchmark_video_core PRIVATE driscord_webrtc_backend driscord::google_webrtc)
    endif()
    driscord_add_test(test_voice_processing ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord_shared driscord_api_gen driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    # WebRTC's logging is process-wide: alone in its binary.
    driscord_add_test(test_webrtc_logging ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_microphone_test ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    # Needs the session's sound server; skips itself without one. A server that stops
    # answering fails each test's connection only after libpulse's 30 s.
    if(UNIX AND NOT APPLE AND PULSE AND PULSE_SIMPLE)
    driscord_add_test(test_system_audio_capture_linux
            SOURCES integration/test_system_audio_capture_linux.cpp
            LIBS driscord_core ${PULSE_SIMPLE} ${PULSE}
            LABELS integration media RUN_SERIAL TIMEOUT 120)
    endif()
    driscord_add_test(test_audio_devices ${media_unit_labels} COST 10
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)
    driscord_add_test(test_sysaudio_adm ${media_unit_labels}
        LIBS driscord_webrtc_backend driscord::google_webrtc
        COMPILE_OPTIONS $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)

    add_executable(bench_audio_dsp EXCLUDE_FROM_ALL bench_audio_dsp.cpp support/environment.cpp)
    target_link_libraries(bench_audio_dsp PRIVATE
        driscord_webrtc_backend driscord_shared driscord_api_gen driscord::google_webrtc)
    target_include_directories(bench_audio_dsp PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_options(bench_audio_dsp PRIVATE ${TEST_WARNING_FLAGS} $<IF:$<BOOL:${MSVC}>,/GR-,-fno-rtti>)

    if(WIN32)
        # Start the longest jobs first so short tests can fill idle slots as they finish.
        set_tests_properties(test_hardware_encoder.0 test_hardware_encoder.1 test_audio_devices
            test_signal_client test_webrtc_runtime test_voice_processing PROPERTIES COST 10)
        driscord_add_test(test_process_win ${media_unit_labels}
            LIBS driscord_webrtc_backend)
    endif()


endif()

option(DRISCORD_REQUIRE_FORMAL_Z3 "Require Python z3-solver for formal core proofs" OFF)
if(NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
    set(_driscord_z3_available FALSE)
    if(Python3_FOUND)
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" -c "import z3"
            RESULT_VARIABLE _driscord_z3_rc
            OUTPUT_QUIET ERROR_QUIET)
        if(_driscord_z3_rc EQUAL 0)
            set(_driscord_z3_available TRUE)
        endif()
    endif()
    if(_driscord_z3_available)
        add_test(NAME formal_media_z3
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/formal/verify_media_z3.py")
        set_tests_properties(formal_media_z3 PROPERTIES LABELS "unit;formal;media" TIMEOUT 60)

        add_test(NAME formal_update_z3
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/formal/verify_update_z3.py")
        set_tests_properties(formal_update_z3 PROPERTIES LABELS "unit;formal;update" TIMEOUT 60)

        add_test(NAME formal_call_policy_z3
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/formal/verify_call_policy_z3.py")
        set_tests_properties(formal_call_policy_z3 PROPERTIES LABELS "unit;formal;calls" TIMEOUT 60)
    elseif(DRISCORD_REQUIRE_FORMAL_Z3)
        message(FATAL_ERROR "DRISCORD_REQUIRE_FORMAL_Z3=ON, but Python3 with z3-solver was not found.")
    else()
        message(STATUS "Skipping formal Z3 tests (Python3 z3-solver not installed)")
    endif()
endif()
