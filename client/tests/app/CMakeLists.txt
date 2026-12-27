find_package(Qt6 REQUIRED COMPONENTS Test QuickTest)

if(MSVC)
    set(CLIENT_TEST_WARNING_FLAGS /W4)
else()
    set(CLIENT_TEST_WARNING_FLAGS -Wall -Wextra -Wpedantic)
endif()

# driscord_client_test(<name> [SUITES <test name> <selector> ...] [TIMEOUT <seconds>] [NO_HOST_AUDIO] SOURCES <client sources relative to app/> LIBS <libs>)
# Each suite builds <test name>.cpp and has a separate CTest entry. Single tests default to <name>.cpp.
# NO_HOST_AUDIO points libpulse at a socket that does not exist, so a test that
# stands up a MediaContext always gets the core's dummy audio device: a stalled
# host PulseAudio server neither slows nor breaks it.
function(driscord_client_test name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "NO_HOST_AUDIO" "TIMEOUT" "SUITES;SOURCES;LIBS")
    if(NOT DEFINED ARG_TIMEOUT)
        set(ARG_TIMEOUT 120)
    endif()
    list(TRANSFORM ARG_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../../app/")
    add_executable(${name} ${ARG_SOURCES})
    if(ARG_SUITES)
        set(tests)
        while(ARG_SUITES)
            list(POP_FRONT ARG_SUITES test_name selector)
            target_sources(${name} PRIVATE ${test_name}.cpp)
            add_test(NAME ${test_name} COMMAND ${name} --suite ${selector})
            list(APPEND tests ${test_name})
        endwhile()
    else()
        target_sources(${name} PRIVATE ${name}.cpp)
        add_test(NAME ${name} COMMAND ${name})
        set(tests ${name})
    endif()
    target_include_directories(${name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        "${CMAKE_BINARY_DIR}/generated"
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(${name} PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(${name} PRIVATE Qt6::Test ${ARG_LIBS})
    set_tests_properties(${tests} PROPERTIES TIMEOUT ${ARG_TIMEOUT})
    if(ARG_NO_HOST_AUDIO)
        set_property(TEST ${tests} APPEND PROPERTY ENVIRONMENT "PULSE_SERVER=unix:/nonexistent/driscord-test")
    endif()
endfunction()

# What a test links to stand up the media side (the call engine over a real
# core, with its audio, our own share and camera, video sinks, signaling
# socket and thumbnails) or the REST side. A test names these lists rather
# than the files in them.
set(DRISCORD_ENGINE_TEST_SOURCES
    app/QmlEnums.cpp
    app/QmlEnums.h
    calls/CallBackend.cpp
    calls/CallEngine.cpp
    calls/QtSignalingSocket.cpp
    api/CallProxyRoute.cpp
    api/ServerRoute.cpp
    calls/VoiceMode.h
    calls/CoreVoiceMode.cpp
    media/VideoSinkIds.cpp
    media/AudioEngine.cpp
    media/CameraController.cpp
    media/CameraEffects.cpp
    media/CameraFrames.cpp
    media/CaptureTargets.cpp
    media/LocalMedia.cpp
    media/PreviewImages.cpp
    media/ThumbnailProvider.cpp
    media/VideoSinks.cpp
    media/VideoFrames.cpp
    storage/AudioSettingsStore.cpp
    storage/DocumentFiles.cpp
    storage/VideoSettingsStore.cpp)
set(DRISCORD_ENGINE_TEST_LIBS
    Qt6::Network Qt6::WebSockets Qt6::Quick Qt6::Multimedia Qt6::MultimediaPrivate driscord_core driscord_api driscord::google_webrtc dseg::dseg)

# Our own audio and voice alone, over a real core.
set(DRISCORD_AUDIO_TEST_SOURCES
    app/QmlEnums.cpp
    app/QmlEnums.h
    calls/VoiceMode.h
    calls/CoreVoiceMode.cpp
    media/VideoSinkIds.cpp
    media/AudioEngine.cpp
    storage/AudioSettingsStore.cpp)
set(DRISCORD_AUDIO_TEST_LIBS Qt6::Quick Qt6::Multimedia driscord_core)

set(DRISCORD_SECRET_STORE_SOURCES
    storage/Aead.cpp
    storage/NativeKeychain.cpp
    storage/SecretStore.cpp
    storage/SecretStoreOrigin.cpp
    storage/SecureStoreWorker.cpp)
set(DRISCORD_API_TEST_SOURCES
    app/Notices.cpp
    app/Timers.cpp
    api/ApiClient.cpp
    api/ServerRoute.cpp
    api/JsonDecoder.cpp
    session/AuthManager.cpp
    session/FormRules.cpp
    ${DRISCORD_SECRET_STORE_SOURCES}
    storage/DocumentFiles.cpp)
set(DRISCORD_API_TEST_LIBS Qt6::Network native_keychain::native_keychain driscord::boringssl_headers driscord::google_webrtc driscord_api)

# A logged-in session: its profile, servers, voice rooms, the
# notices they post and its call, over support/fake_call_backend.h
# (support/session_harness.h builds one).
set(DRISCORD_SESSION_TEST_SOURCES
    app/QmlEnums.cpp
    app/QmlEnums.h
    media/AttachmentMediaPlayer.cpp
    media/Soundboard.cpp
    activities/Activities.cpp
    activities/ActivitySession.cpp
    activities/ActivityPresentation.cpp
    activities/ActivityPageRequests.cpp
    activities/ActivityBridge.cpp
    activities/ActivityBrowserPolicy.cpp
    activities/authorization/ActivityAuthorization.cpp
    activities/authorization/BrowserSessionAuthorization.cpp
    activities/runtime/ActivityRuntimeBroker.cpp
    app/NetworkWatcher.cpp
    app/Notices.cpp
    calls/Call.cpp
    calls/CallBackend.cpp
    calls/Participants.cpp
    calls/Tiles.cpp
    calls/VoiceMode.h
    calls/CoreVoiceMode.cpp
    media/VideoSinkIds.cpp
    api/QtGatewaySocket.cpp
    api/ServerRoute.cpp
    data/AttachmentCache.cpp
    data/AvatarImageProvider.cpp
    data/Directory.cpp
    data/DirectoryInvites.cpp
    data/DirectoryInvites.h
    data/DirectoryMembers.cpp
    data/DirectoryMembers.h
    data/Emoji.cpp
    data/Gateway.cpp
    data/GifSearch.cpp
    data/MessageMedia.cpp
    data/MessageMedia.h
    data/Messages.cpp
    data/MessageTimeline.cpp
    data/MessageTimeline.h
    data/RecordModel.cpp
    data/UserDirectory.cpp
    data/UserModels.cpp
    data/VoiceChannels.cpp
    data/VoiceRooms.cpp
    session/Profile.cpp
    session/Session.cpp
    session/SessionCalls.cpp
    session/SessionPreviews.cpp
    session/SessionSpaces.cpp
    storage/ActivitySettingsStore.cpp
    storage/EncryptedCache.cpp
    storage/SessionCache.cpp
    storage/BrowserAvatarPicker.cpp
    storage/BrowserAvatarPicker.h
    storage/AudioSettingsStore.cpp
    spaces/SpaceAvatars.cpp
    spaces/SpaceAvatars.h
    spaces/SpaceCanvas.cpp
    spaces/SpaceDepthScene.cpp
    spaces/SpaceCanvas.h
    spaces/SpaceEditSession.cpp
    spaces/SpaceEditSession.h
    spaces/SpacesScene.cpp
    spaces/SpacesWalls.cpp
    spaces/SpacesResourceCache.cpp
    spaces/SpacesDocuments.cpp)
set(DRISCORD_SESSION_TEST_LIBS ${DRISCORD_LOG_ZLIB} Qt6::Network Qt6::WebSockets Qt6::Quick Qt6::Multimedia driscord_core driscord_api driscord_update driscord::boringssl_headers driscord::google_webrtc)

add_executable(benchmark_loading ../api/benchmark_loading.cpp)
target_include_directories(benchmark_loading PRIVATE ../api)
target_link_libraries(benchmark_loading PRIVATE driscord_api_gen)

if(UNIX AND NOT APPLE)
    add_executable(benchmark_client_data
        benchmark_client_data.cpp
        ../../app/api/ApiClient.cpp
        ../../app/api/JsonDecoder.cpp
        ../../app/api/ServerRoute.cpp
        ../../app/app/Timers.cpp
        ../../app/data/AttachmentCache.cpp
        ../../app/data/ChatFeedModel.cpp
        ../../app/data/DirectoryMembers.cpp
        ../../app/data/MessageTimeline.cpp
        ../../app/data/RecordModel.cpp
        ../../app/data/UserDirectory.cpp
        ../../app/data/UserModels.cpp
        ../../app/storage/DocumentFiles.cpp)
    target_include_directories(benchmark_client_data PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../api
        "${CMAKE_BINARY_DIR}/generated"
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(benchmark_client_data PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(benchmark_client_data PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::Qml
        driscord_core
        driscord_api
        driscord_shared)

    add_executable(benchmark_storage
        benchmark_storage.cpp
        ../../app/data/AttachmentCache.cpp
        ../../app/storage/Aead.cpp
        ../../app/storage/DocumentFiles.cpp
        ../../app/storage/EncryptedCache.cpp)
    target_include_directories(benchmark_storage PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        "${CMAKE_BINARY_DIR}/generated"
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(benchmark_storage PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(benchmark_storage PRIVATE
        Qt6::Core
        Qt6::Gui
        driscord_core
        driscord_api
        driscord_shared
        driscord::boringssl_headers
        driscord::google_webrtc)

    add_executable(benchmark_spaces
        benchmark_spaces.cpp
        ../../app/data/RecordModel.cpp
        ../../app/spaces/SpaceAvatars.cpp
        ../../app/spaces/SpaceCanvas.cpp
        ../../app/spaces/SpaceDepthScene.cpp
        ../../app/spaces/SpaceEditSession.cpp
        ../../app/spaces/SpacesDocuments.cpp
        ../../app/spaces/SpacesResourceCache.cpp
        ../../app/spaces/SpacesScene.cpp
        ../../app/spaces/SpacesWalls.cpp)
    target_include_directories(benchmark_spaces PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        "${CMAKE_BINARY_DIR}/generated"
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(benchmark_spaces PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(benchmark_spaces PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        driscord_core
        driscord_api
        driscord_shared)
endif()

# Linux-only benchmark harness (uses CLOCK_PROCESS_CPUTIME_ID and glibc malloc interposition).
if(UNIX AND NOT APPLE)
    add_executable(benchmark_video_app
        benchmark_video_app.cpp
        ../../app/media/CameraEffects.cpp
        ../../app/media/CameraFrames.cpp
        ../../app/media/FusedVideoMaterial.cpp
        ../../app/media/FusedVideoOutput.cpp
        ../../app/media/VideoFrames.cpp
        ../../app/media/VideoSinks.cpp
        ../../app/storage/DocumentFiles.cpp)
    target_include_directories(benchmark_video_app PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        "${CMAKE_BINARY_DIR}/generated"
        ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(benchmark_video_app PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(benchmark_video_app PRIVATE
        Qt6::Quick
        Qt6::Multimedia
        Qt6::MultimediaPrivate
        driscord_video_shaders
        driscord_core
        driscord::google_webrtc
        dseg::dseg)
    set_source_files_properties("${DRISCORD_DSEG_MODEL_PATH}"
        PROPERTIES QT_RESOURCE_ALIAS portrait_pp_humansegv2_lite.dseg)
    qt_add_resources(benchmark_video_app camera_model PREFIX "/camera"
        FILES "${DRISCORD_DSEG_MODEL_PATH}")
endif()

# External wss:// LiveKit soak runner using Qt's OS TLS/proxy stack
# (QtSignalingSocket + QNetworkAccessManager) over the shared Qt-free soak logic.
if(NOT ANDROID AND NOT IOS)
    add_executable(livekit_soak_tls
        livekit_soak_tls.cpp
        ../../app/calls/QtSignalingSocket.cpp
        ../../app/api/CallProxyRoute.cpp
        ../../app/api/ServerRoute.cpp
        ../core/integration/soak_runner.cpp
        ../core/support/soak_metrics.cpp
        ../core/support/livekit_server.cpp
        ../core/support/livekit_heard.cpp
        ../core/support/test_signaling_socket.cpp
        ../core/support/screen_content.cpp
        ../core/support/audio_probe.cpp
        ../core/support/paced_feed.cpp)
    target_include_directories(livekit_soak_tls PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/../../core
        ${CMAKE_CURRENT_SOURCE_DIR}/../../core/utils
        ${CMAKE_SOURCE_DIR}/shared
        ${CMAKE_SOURCE_DIR}/shared/utils
        ${CMAKE_CURRENT_SOURCE_DIR}/../core
        ${CMAKE_CURRENT_SOURCE_DIR}/../core/support)
    target_compile_options(livekit_soak_tls PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_include_directories(livekit_soak_tls SYSTEM PRIVATE
        $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(livekit_soak_tls PRIVATE
        DRISCORD_SOAK_REPORT_DIR="${CMAKE_CURRENT_BINARY_DIR}"
        $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_COMPILE_DEFINITIONS>)
    target_link_libraries(livekit_soak_tls PRIVATE
        Qt6::Core
        Qt6::Network
        Qt6::WebSockets
        driscord_core
        driscord_webrtc_backend
        driscord::boringssl_headers
        $<LINK_ONLY:driscord::google_webrtc>)
    if(WIN32)
        target_link_libraries(livekit_soak_tls PRIVATE ws2_32)
    endif()
endif()

driscord_client_test(test_json_decoder
    SOURCES api/JsonDecoder.cpp
    LIBS driscord_shared)

driscord_client_test(test_proxy_versions
    SUITES
        test_proxy_archive archive
        test_proxy_versions versions
    SOURCES api/ProxyVersions.cpp api/ProxyVersions.h api/ProxyArchive.cpp
    LIBS Qt6::Network Qt6::Qml ${DRISCORD_LOG_ZLIB})

add_test(NAME test_qttest_suite_selection COMMAND test_proxy_versions --suite versions -functions)
set_tests_properties(test_qttest_suite_selection PROPERTIES
    TIMEOUT 30
    PASS_REGULAR_EXPRESSION "progressDoesNotRebuildVersionList"
    FAIL_REGULAR_EXPRESSION "extract[(]")

driscord_client_test(test_proxy_link
    SOURCES api/ProxyLink.cpp
    LIBS Qt6::Network)

driscord_client_test(test_server_route
    SOURCES api/ServerRoute.cpp
    LIBS Qt6::Network)

driscord_client_test(test_encrypted_cache
    SOURCES storage/Aead.cpp storage/EncryptedCache.cpp
    LIBS driscord_shared Qt6::Network driscord::boringssl_headers driscord::google_webrtc)

driscord_client_test(test_avatar_images
    SUITES
        test_avatar_tint tint
        test_avatar_images images
    SOURCES storage/Aead.cpp storage/EncryptedCache.cpp data/AvatarImageProvider.cpp ui/AvatarTintProvider.cpp
    LIBS driscord_api driscord_shared driscord_sandboxed_image_decoder Qt6::Quick Qt6::Network
        driscord::boringssl_headers driscord::google_webrtc)
set_tests_properties(test_avatar_images PROPERTIES COST 20)

driscord_client_test(test_secret_store
    SOURCES ${DRISCORD_SECRET_STORE_SOURCES}
    LIBS driscord_api Qt6::Network native_keychain::native_keychain driscord::boringssl_headers driscord::google_webrtc)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(test_secret_store PRIVATE Qt6::DBus)
    add_test(NAME test_secret_store_no_bus
        COMMAND $<TARGET_FILE:test_secret_store> nativeBackendWithoutSecretService)
    set_tests_properties(test_secret_store_no_bus PROPERTIES
        TIMEOUT 30
        ENVIRONMENT "DRISCORD_TEST_ISOLATED_KEYCHAIN=1;DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null;QT_NO_GLIB=1")
    find_program(DRISCORD_DBUS_RUN_SESSION dbus-run-session)
    if(DRISCORD_DBUS_RUN_SESSION)
        add_test(NAME test_secret_store_native
            COMMAND "${DRISCORD_DBUS_RUN_SESSION}"
                --config-file=${CMAKE_CURRENT_SOURCE_DIR}/secret-store-dbus.conf --
                $<TARGET_FILE:test_secret_store> nativeBackendWithoutSecretService)
        add_test(NAME test_secret_store_migration
            COMMAND "${DRISCORD_DBUS_RUN_SESSION}"
                --config-file=${CMAKE_CURRENT_SOURCE_DIR}/secret-store-dbus.conf --
                $<TARGET_FILE:test_secret_store> nativeBackendMigratesSessions)
        set_tests_properties(test_secret_store_native test_secret_store_migration PROPERTIES
            TIMEOUT 30
            ENVIRONMENT "DRISCORD_TEST_ISOLATED_KEYCHAIN=1;QT_NO_GLIB=1")
        set_property(TEST test_secret_store_migration APPEND PROPERTY ENVIRONMENT "KDE_SESSION_VERSION=6")
    else()
        message(STATUS "Skipping native Secret Service test: dbus-run-session not found")
    endif()
endif()

# One block per test.

driscord_client_test(test_browser_authorization
    SUITES
        test_activity_authorization activity
        test_browser_session_authorization browser_session
    SOURCES activities/authorization/ActivityAuthorization.cpp activities/authorization/BrowserSessionAuthorization.cpp
    LIBS Qt6::Qml Qt6::WebSockets driscord_shared)

add_executable(activity_runtime_fixture support/activity_runtime_fixture.cpp)
target_compile_options(activity_runtime_fixture PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
driscord_client_test(test_activity_runtime_broker
    SOURCES activities/runtime/ActivityRuntimeBroker.cpp
    LIBS driscord_update)
add_dependencies(test_activity_runtime_broker activity_runtime_fixture)
target_compile_definitions(test_activity_runtime_broker PRIVATE
    DRISCORD_ACTIVITY_RUNTIME_FIXTURE="$<TARGET_FILE:activity_runtime_fixture>")

driscord_client_test(test_app_config SOURCES app/AppConfig.cpp LIBS driscord_shared)

driscord_client_test(test_language_settings SOURCES app/LanguageSettings.cpp LIBS Qt6::Qml)
target_compile_definitions(test_language_settings PRIVATE
    DRISCORD_RUSSIAN_CATALOG="${CMAKE_CURRENT_SOURCE_DIR}/../../translations/driscord_ru.ts")
qt_add_resources(test_language_settings "language_test_translations"
    PREFIX "/translations" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../translations"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/driscord_ru.qm")

driscord_client_test(test_log_archive SOURCES app/LogArchive.cpp storage/DocumentFiles.cpp LIBS driscord_shared ${DRISCORD_LOG_ZLIB})
driscord_client_test(test_process_memory SOURCES app/ProcessMemory.cpp)
target_include_directories(test_process_memory PRIVATE ${CMAKE_SOURCE_DIR}/client/core)
driscord_client_test(test_system_info SOURCES app/SystemInfo.cpp LIBS Qt6::Gui)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
target_compile_definitions(test_log_archive PRIVATE DRISCORD_TEST_PYTHON="${Python3_EXECUTABLE}")

driscord_client_test(test_log_exporter
    SOURCES app/CrashSentinel.cpp app/LogArchive.cpp app/LogExporter.cpp app/Notices.cpp storage/DocumentFiles.cpp LIBS Qt6::Qml driscord_api_gen ${DRISCORD_LOG_ZLIB})

driscord_client_test(test_local_profile
    SOURCES app/LocalProfile.cpp ${DRISCORD_SECRET_STORE_SOURCES} storage/AudioSettingsStore.cpp
    LIBS driscord_api driscord_core Qt6::Network native_keychain::native_keychain
        driscord::boringssl_headers driscord::google_webrtc)

driscord_client_test(test_invite_protocol
    SUITES
        test_invite_protocol protocol
        test_linux_invite_protocol linux_protocol
        test_invite_url_events url_events
        test_invite_activation activation
    SOURCES app/InviteProtocol.cpp app/LinuxInviteProtocol.cpp app/InviteUrlEvents.cpp app/InviteActivation.cpp
    LIBS Qt6::Gui Qt6::Network driscord_api)
if(WIN32)
    target_link_libraries(test_invite_protocol PRIVATE shell32 advapi32 user32)
endif()

driscord_client_test(test_settings_search
    SUITES
        test_settings_search_matcher matcher
        test_settings_search_model model
    SOURCES settings/SettingsSearchEntry.cpp settings/SettingsSearchModel.cpp settings/SettingsSearchMatcher.cpp app/LanguageSettings.cpp
    LIBS Qt6::Qml Qt6::Gui)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Qt6::Gui is linked solely for its static QMetaType (e.g. QFont/4097)
    # registrations with QCoreApplication; prevent -Wl,--as-needed from dropping it.
    target_link_options(test_settings_search PRIVATE -Wl,--no-as-needed)
endif()
qt_add_resources(test_settings_search "settings_search_model_test_translations"
    PREFIX "/translations" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../translations"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/driscord_ru.qm")

driscord_client_test(test_settings_store
    SOURCES storage/ActivitySettingsStore.cpp storage/AudioSettingsStore.cpp storage/VideoSettingsStore.cpp storage/DocumentFiles.cpp
    LIBS driscord_core driscord_api)

driscord_client_test(test_api_client
    SOURCES api/ApiClient.cpp api/JsonDecoder.cpp api/ServerRoute.cpp storage/DocumentFiles.cpp ../api/telemetry/uploader.cpp
    LIBS Qt6::Network driscord_api_gen)
target_include_directories(test_api_client PRIVATE ${CMAKE_SOURCE_DIR}/client)

driscord_client_test(test_attachment_cache
    SOURCES data/AttachmentCache.cpp
    LIBS Qt6::Gui driscord_api driscord_sandboxed_image_decoder)

driscord_client_test(test_attachment_player
    SOURCES api/ApiClient.cpp api/JsonDecoder.cpp api/ServerRoute.cpp media/AttachmentMediaPlayer.cpp storage/DocumentFiles.cpp
    LIBS ${DRISCORD_API_TEST_LIBS} Qt6::Multimedia Qt6::Qml)
target_compile_definitions(test_attachment_player PRIVATE DRISCORD_TEST_MEDIA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

driscord_client_test(test_auth_manager
    SOURCES ${DRISCORD_API_TEST_SOURCES}
    LIBS ${DRISCORD_API_TEST_LIBS})

# These tests share the same session build. The application test compiles its
# own variant with different feature definitions.
set(session_sources ${DRISCORD_SESSION_TEST_SOURCES} ${DRISCORD_API_TEST_SOURCES})
list(REMOVE_DUPLICATES session_sources)
list(TRANSFORM session_sources PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../../app/")
add_library(driscord_session_test_objects OBJECT ${session_sources})
target_include_directories(driscord_session_test_objects PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../app
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    "${CMAKE_BINARY_DIR}/generated"
    ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(driscord_session_test_objects PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
target_link_libraries(driscord_session_test_objects PUBLIC
    Qt6::Test ${DRISCORD_SESSION_TEST_LIBS} ${DRISCORD_API_TEST_LIBS})

foreach(name IN ITEMS test_session test_session_cache test_spaces_session test_call test_voice_channels test_messages test_directory_members)
    driscord_client_test(${name} LIBS driscord_session_test_objects)
endforeach()
driscord_client_test(test_media_diagnostics
    SOURCES calls/MediaDiagnostics.cpp calls/MediaDiagnostics.h
    LIBS driscord_session_test_objects)
set_tests_properties(test_session PROPERTIES COST 50)
set_tests_properties(test_spaces_session PROPERTIES COST 35)
set_tests_properties(test_messages PROPERTIES COST 25)
set_tests_properties(test_session_cache PROPERTIES COST 20)

driscord_client_test(test_spaces_resource_cache
    SOURCES spaces/SpacesResourceCache.cpp LIBS Qt6::Gui driscord_api driscord_sandboxed_image_decoder)
file(GLOB space_pick_assets CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/spaces/*.png")
qt_add_resources(test_spaces_session "test_space_pick_assets"
    PREFIX "/spaces" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/spaces"
    FILES ${space_pick_assets})

driscord_client_test(test_activities
    SOURCES
        activities/cef/CefActivityBrowser.cpp
        activities/cef/CefActivityFrames.cpp
        activities/cef/CefActivityRuntime.cpp
        activities/cef/CefActivitySmoke.cpp
    LIBS driscord_session_test_objects)
add_dependencies(test_activities activity_runtime_fixture)
target_compile_definitions(test_activities PRIVATE
    DRISCORD_ACTIVITY_RUNTIME_FIXTURE="$<TARGET_FILE:activity_runtime_fixture>")
set_tests_properties(test_activities PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" COST 100)

driscord_client_test(test_activity_browser_policy
    SOURCES activities/ActivityBrowserPolicy.cpp
    LIBS driscord_api driscord_core Qt6::Qml)

if(TARGET driscord_cef)
    add_executable(test_cef_keyboard
        test_cef_keyboard.cpp
        ../../app/activities/cef/CefActivityKeyboard.cpp)
    target_include_directories(test_cef_keyboard PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app)
    target_include_directories(test_cef_keyboard SYSTEM PRIVATE "${CEF_ROOT}")
    target_compile_definitions(test_cef_keyboard PRIVATE
        DRISCORD_CEF_ACTIVITIES=1
        CEF_API_VERSION=CEF_API_VERSION_LAST)
    if(WIN32)
        target_compile_definitions(test_cef_keyboard PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    target_compile_options(test_cef_keyboard PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(test_cef_keyboard PRIVATE Qt6::Gui Qt6::Test)
    add_test(NAME test_cef_keyboard COMMAND test_cef_keyboard)
    set_tests_properties(test_cef_keyboard PROPERTIES TIMEOUT 120)
endif()

driscord_client_test(test_relay_cef LIBS Qt6::Qml)
qt_add_resources(test_relay_cef "relay_test_script"
    PREFIX "/activities" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/activities"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/activities/relay-cef.js")

driscord_client_test(test_cef_gpu_pool)

if(TARGET driscord_cef AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(test_cef_process
        test_cef_process.cpp
        ../../app/activities/cef/CefActivityProcess.cpp
        ../../app/activities/cef/ActivityVideoFrame.cpp)
    target_include_directories(test_cef_process PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/../../core
        ${PROJECT_SOURCE_DIR}/shared)
    target_compile_options(test_cef_process PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(test_cef_process PRIVATE driscord_cef_process Qt6::Core Qt6::Test)
    add_test(NAME test_cef_process COMMAND test_cef_process)
    set_tests_properties(test_cef_process PROPERTIES TIMEOUT 120)

    add_executable(test_cef_activity_lifecycle
        test_cef_activity_lifecycle.cpp
        ../../app/activities/cef/CefActivityBrowser.cpp
        ../../app/activities/cef/CefActivityFrames.cpp
        ../../app/activities/cef/CefActivityRuntime.cpp
        ../../app/activities/cef/CefActivitySmoke.cpp
        ../../app/activities/cef/CefActivityKeyboard.cpp
        ../../app/activities/cef/CefActivityProcess.cpp
        ../../app/activities/cef/ActivityVideoFrame.cpp
        ../../app/activities/cef/CefActivityGpuFrames_linux.cpp)
    target_include_directories(test_cef_activity_lifecycle PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        "${CMAKE_BINARY_DIR}/generated"
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../core
        ${PROJECT_SOURCE_DIR}/shared)
    target_compile_definitions(test_cef_activity_lifecycle PRIVATE DRISCORD_CEF_LIFECYCLE_TEST=1)
    target_compile_options(test_cef_activity_lifecycle PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(test_cef_activity_lifecycle PRIVATE
        driscord_session_test_objects
        driscord_cef_process
        OpenGL::EGL
        Qt6::Quick
        Qt6::Multimedia
        Qt6::Test)
    qt_add_resources(test_cef_activity_lifecycle "cef_lifecycle_relay_script"
        PREFIX "/activities" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/activities"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/activities/relay-cef.js")
    add_test(NAME test_cef_activity_lifecycle COMMAND test_cef_activity_lifecycle)
    set_tests_properties(test_cef_activity_lifecycle PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 120)
endif()

if(WIN32)
    add_executable(test_cef_gpu_frames
        test_cef_gpu_frames.cpp
        ../../app/activities/cef/CefActivityGpuFrames_win.cpp)
    target_include_directories(test_cef_gpu_frames PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app)
    if(WIN32 AND NOT CMAKE_HOST_WIN32)
        target_include_directories(test_cef_gpu_frames PRIVATE "${_driscord_cef_compat}")
    endif()
    target_compile_options(test_cef_gpu_frames PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_link_libraries(test_cef_gpu_frames PRIVATE
        Qt6::Core Qt6::Gui Qt6::Quick Qt6::Qml Qt6::Test
        d3d11 dxgi d3dcompiler)
    add_test(NAME test_cef_gpu_frames COMMAND test_cef_gpu_frames)
    set_tests_properties(test_cef_gpu_frames PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QSG_RHI_BACKEND=d3d11")
endif()

qt_add_resources(test_messages "test_emoji_list"
    PREFIX "/emoji" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/emoji"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/emoji/emoji.tsv")

# The application as main() makes it, pointed at a scripted API: the
# window's screen follows the stored session's restore and the session.
set(DRISCORD_APPLICATION_TEST_SOURCES
    app/AppearanceSettings.cpp
    app/Application.cpp
    storage/ProxyProfiles.cpp
    api/ProxyVersions.cpp
    api/ProxyVersions.h
    api/ProxyArchive.cpp
    api/ProxyLink.cpp
    api/ProxyManager.cpp
    api/ProxyManager.h
    api/ProxyTunnel.cpp
    api/ProxyTunnel.h
    api/CallProxyCheck.cpp
    api/CallProxyCheck.h
    api/CallProxyRoute.cpp
    calls/MediaDiagnostics.cpp
    calls/MediaDiagnostics.h
    app/ServerSelection.cpp
    app/LanguageSettings.cpp
    app/AndroidCallService.cpp
    app/InviteActivation.cpp
    app/LogArchive.cpp
    app/CrashSentinel.cpp
    app/LogExporter.cpp
    app/ProcessMemory.cpp
    app/SleepBlocker.cpp
    ui/AvatarTintProvider.cpp
    ui/Keybinds.cpp
    update/UpdateManager.cpp
    update/FilesystemPath.cpp
    window/DesktopNotifications.cpp
    window/DesktopNotifications.h
    window/SystemTray.cpp
    window/SystemTray.h
    window/TrayStyle.cpp
    window/TrayStyle.h
    window/OverlaySettings.cpp
    window/OverlayWindow.cpp
    window/OverlayWindow.h
    ${DRISCORD_ENGINE_TEST_SOURCES}
    ${DRISCORD_SESSION_TEST_SOURCES}
    ${DRISCORD_API_TEST_SOURCES})
list(REMOVE_DUPLICATES DRISCORD_APPLICATION_TEST_SOURCES)
driscord_client_test(test_application NO_HOST_AUDIO
    SOURCES ${DRISCORD_APPLICATION_TEST_SOURCES}
    LIBS ${DRISCORD_ENGINE_TEST_LIBS} ${DRISCORD_SESSION_TEST_LIBS} ${DRISCORD_API_TEST_LIBS}
        Qt6::Widgets driscord_update)
driscord_configure_overlay(test_application)
qt_add_resources(test_application "application_test_translations"
    PREFIX "/translations" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../translations"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/driscord_ru.qm")
if(WIN32)
    target_link_libraries(test_application PRIVATE user32)
endif()
if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    target_link_libraries(test_application PRIVATE Qt6::DBus)
endif()
target_include_directories(test_application PRIVATE "${CMAKE_BINARY_DIR}/generated")

driscord_client_test(test_test_control NO_HOST_AUDIO
    SOURCES ${DRISCORD_APPLICATION_TEST_SOURCES}
        app/UiResponsivenessMonitor.cpp
        testing/TestControlServer.cpp
    LIBS ${DRISCORD_ENGINE_TEST_LIBS} ${DRISCORD_SESSION_TEST_LIBS} ${DRISCORD_API_TEST_LIBS}
        Qt6::Widgets driscord_update)
driscord_configure_overlay(test_test_control)
qt_add_resources(test_test_control "test_control_test_translations"
    PREFIX "/translations" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../translations"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/driscord_ru.qm")
if(WIN32)
    target_link_libraries(test_test_control PRIVATE user32)
endif()
if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    target_link_libraries(test_test_control PRIVATE Qt6::DBus)
endif()
target_include_directories(test_test_control PRIVATE "${CMAKE_BINARY_DIR}/generated" "${CMAKE_SOURCE_DIR}/client/core")

set(engine_sources ${DRISCORD_ENGINE_TEST_SOURCES})
list(TRANSFORM engine_sources PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../../app/")
add_library(driscord_engine_test_objects OBJECT ${engine_sources})
target_include_directories(driscord_engine_test_objects PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../app
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    "${CMAKE_BINARY_DIR}/generated"
    ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(driscord_engine_test_objects PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
target_link_libraries(driscord_engine_test_objects PUBLIC Qt6::Test ${DRISCORD_ENGINE_TEST_LIBS})

driscord_client_test(test_call_engine NO_HOST_AUDIO
    LIBS driscord_engine_test_objects)

driscord_client_test(test_audio_engine NO_HOST_AUDIO
    SOURCES ${DRISCORD_AUDIO_TEST_SOURCES}
    LIBS ${DRISCORD_AUDIO_TEST_LIBS})

driscord_client_test(test_system_tray NO_HOST_AUDIO
    SOURCES
        window/DesktopNotifications.cpp
        window/DesktopNotifications.h
        window/SystemTray.cpp
        window/SystemTray.h
        window/TrayStyle.cpp
        window/TrayStyle.h
        update/UpdateManager.cpp
        update/FilesystemPath.cpp
        ${DRISCORD_AUDIO_TEST_SOURCES}
    LIBS ${DRISCORD_AUDIO_TEST_LIBS} Qt6::Network Qt6::Widgets driscord_update)
if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
    target_link_libraries(test_system_tray PRIVATE Qt6::DBus)
endif()

# Our share and camera as the window has them, over a real core's.
driscord_client_test(test_local_media NO_HOST_AUDIO
    TIMEOUT 240
    LIBS driscord_engine_test_objects)

driscord_client_test(test_capture_targets
    SOURCES media/CaptureTargets.cpp media/ThumbnailProvider.cpp
    LIBS Qt6::Quick driscord_core)

driscord_client_test(test_video_shaders
    SOURCES
        media/FusedVideoMaterial.cpp
        media/FusedVideoOutput.cpp
        media/VideoSinks.cpp
        media/VideoFrames.cpp
    LIBS
        Qt6::Quick
        Qt6::Multimedia
        Qt6::MultimediaPrivate
        driscord_video_shaders
        driscord::google_webrtc
        driscord_core)

driscord_client_test(test_participants
    SOURCES
        app/QmlEnums.cpp
        app/QmlEnums.h
        calls/Participants.cpp
        calls/TileControls.cpp
        calls/Tiles.cpp
        calls/VoiceMode.h
        calls/CoreVoiceMode.cpp
        media/VideoSinkIds.cpp
        data/UserModels.cpp
        storage/DocumentFiles.cpp
    LIBS Qt6::Gui Qt6::Multimedia driscord_core driscord_api)

driscord_client_test(test_stream_stats
    SOURCES calls/StreamStats.cpp
    LIBS Qt6::Quick driscord_core)

driscord_client_test(test_camera_frames
    SOURCES media/CameraFrames.cpp
    LIBS Qt6::Multimedia driscord_core)

driscord_client_test(test_camera_effects
    SOURCES media/CameraEffects.cpp storage/DocumentFiles.cpp
    LIBS Qt6::Multimedia driscord_core driscord::google_webrtc dseg::dseg)
set_source_files_properties("${DRISCORD_DSEG_MODEL_PATH}"
    PROPERTIES QT_RESOURCE_ALIAS portrait_pp_humansegv2_lite.dseg)
qt_add_resources(test_camera_effects camera_model PREFIX "/camera"
    FILES "${DRISCORD_DSEG_MODEL_PATH}")

driscord_client_test(test_preview_images
    SOURCES media/PreviewImages.cpp
    LIBS Qt6::Gui driscord_core)

driscord_client_test(test_stream_window
    SOURCES window/StreamWindow.cpp window/StreamWindow.h
    LIBS Qt6::Quick driscord_shared)

if(WIN32)
    driscord_client_test(test_native_resize_pump
        SOURCES window/NativeResizePump.cpp window/NativeResizePump.h
        LIBS Qt6::Quick user32 comctl32 dwmapi)
    set_tests_properties(test_native_resize_pump PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=windows;QSG_RHI_BACKEND=d3d11")
endif()

set(PROXY_TEST_SOURCES
    calls/QtSignalingSocket.cpp api/ServerRoute.cpp api/CallProxyRoute.cpp api/ProxyLink.cpp
    api/ProxyTunnel.cpp api/ProxyTunnel.h api/ProxyManager.cpp api/ProxyManager.h
    api/ProxyVersions.cpp api/ProxyVersions.h api/ProxyArchive.cpp)
driscord_client_test(test_qt_signaling_socket
    SOURCES ${PROXY_TEST_SOURCES} api/CallProxyCheck.cpp api/CallProxyCheck.h
    LIBS Qt6::Network Qt6::WebSockets Qt6::Qml driscord_core ${DRISCORD_LOG_ZLIB})

if(WIN32 OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING))
    add_custom_target(stage_test_proxy_engine
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:test_qt_signaling_socket>/proxy"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${DRISCORD_PROXY_ENGINE_BINARY}"
            "$<TARGET_FILE_DIR:test_qt_signaling_socket>/proxy/sing-box${CMAKE_EXECUTABLE_SUFFIX}"
        VERBATIM)
    list(TRANSFORM PROXY_TEST_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../../app/")
    add_executable(proxy_call_e2e proxy_call_e2e.cpp ${PROXY_TEST_SOURCES}
        ../core/support/livekit_server.cpp ../core/support/livekit_heard.cpp
        ../core/support/test_signaling_socket.cpp ../core/support/paced_feed.cpp)
    target_include_directories(proxy_call_e2e PRIVATE ../../app ../../core ../../core/utils
        ${CMAKE_SOURCE_DIR}/shared ${CMAKE_SOURCE_DIR}/shared/utils ../core ../core/support)
    if(WIN32)
        target_compile_definitions(proxy_call_e2e PRIVATE DRISCORD_TEST_PROXY_CA=1)
        target_compile_definitions(test_qt_signaling_socket PRIVATE DRISCORD_TEST_PROXY_CA=1)
    endif()
    target_compile_options(proxy_call_e2e PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
    target_include_directories(proxy_call_e2e SYSTEM PRIVATE
        $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(proxy_call_e2e PRIVATE
        $<TARGET_PROPERTY:driscord_google_webrtc,INTERFACE_COMPILE_DEFINITIONS>)
    target_link_libraries(proxy_call_e2e PRIVATE Qt6::Test Qt6::Network Qt6::WebSockets Qt6::Qml
        driscord_core driscord_webrtc_backend driscord::boringssl_headers
        $<LINK_ONLY:driscord::google_webrtc> ${DRISCORD_LOG_ZLIB})
    foreach(proxy_test IN ITEMS proxy_call_e2e test_application test_qt_signaling_socket test_proxy_versions)
        add_dependencies(${proxy_test} stage_test_proxy_engine)
    endforeach()
endif()

if((WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux") AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    foreach(protocol IN ITEMS vless hysteria2 socks5 http_connect)
        add_test(NAME test_proxy_call_e2e_${protocol}
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/proxy_call_e2e.py"
                "${DRISCORD_PROXY_ENGINE_BINARY}" "$<TARGET_FILE:proxy_call_e2e>" ${protocol})
        set_tests_properties(test_proxy_call_e2e_${protocol} PROPERTIES
            TIMEOUT 30 SKIP_RETURN_CODE 77 LABELS "integration;client;media;proxy"
            ENVIRONMENT "PULSE_SERVER=unix:/nonexistent/driscord-test")
    endforeach()
    set_property(TEST test_proxy_link APPEND PROPERTY ENVIRONMENT "DRISCORD_SING_BOX=${DRISCORD_PROXY_ENGINE_BINARY}")
    add_test(NAME test_proxy_integration
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/proxy_integration.py"
            "${DRISCORD_PROXY_ENGINE_BINARY}" "$<TARGET_FILE:test_qt_signaling_socket>")
    set_tests_properties(test_proxy_integration PROPERTIES TIMEOUT 120 LABELS "integration;client" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

driscord_client_test(test_qt_gateway_socket
    SOURCES api/QtGatewaySocket.cpp api/JsonDecoder.cpp api/ServerRoute.cpp
    LIBS Qt6::Network Qt6::WebSockets driscord_api)

driscord_client_test(test_keybinds
    SOURCES ui/Keybinds.cpp
    LIBS Qt6::Gui Qt6::Qml driscord_shared)
if(WIN32)
    target_link_libraries(test_keybinds PRIVATE user32)
endif()

driscord_client_test(test_overlay_settings
    SOURCES window/OverlaySettings.cpp window/OverlayWindow.cpp window/OverlayWindow.h
    LIBS Qt6::Gui Qt6::Qml driscord_shared)
driscord_configure_overlay(test_overlay_settings)

# Run manually with the native platform to inspect the layer surface and an
# ordinary xdg window side by side. --interactive enables overlay input.
add_executable(overlay_window_fixture
    support/overlay_window_fixture.cpp
    ../../app/window/OverlayWindow.cpp
    ../../app/window/OverlayWindow.h)
target_include_directories(overlay_window_fixture PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../app)
target_compile_options(overlay_window_fixture PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
driscord_configure_overlay(overlay_window_fixture)

driscord_client_test(test_overlay_participants
    SOURCES calls/OverlayParticipants.cpp
    LIBS Qt6::Gui Qt6::Qml driscord_core driscord_api)

driscord_client_test(test_user_models
    SOURCES api/ApiClient.cpp api/JsonDecoder.cpp api/ServerRoute.cpp data/UserDirectory.cpp data/UserModels.cpp storage/DocumentFiles.cpp
    LIBS Qt6::Gui Qt6::Network driscord_core driscord_api)

driscord_client_test(test_record_model SOURCES data/RecordModel.cpp data/ChatFeedModel.cpp LIBS Qt6::Qml)

driscord_client_test(test_update_manager
    SOURCES app/QmlEnums.cpp app/QmlEnums.h update/UpdateManager.cpp update/FilesystemPath.cpp
    LIBS Qt6::Network driscord_update
        driscord::boringssl_headers $<LINK_ONLY:driscord::google_webrtc>)
target_include_directories(test_update_manager PRIVATE ${CMAKE_SOURCE_DIR}/client/tests/core/support)

set(DRISCORD_CLIENT_TEST_RUNNER driscord_client)
if(WIN32)
    set(DRISCORD_CLIENT_TEST_RUNNER "${DRISCORD_CEF_BOOTSTRAP_PATH}")
elseif(APPLE AND DRISCORD_CEF_MAC_APP_DIR)
    set(DRISCORD_CLIENT_TEST_RUNNER "${DRISCORD_CEF_MAC_APP_DIR}/Contents/MacOS/driscord_client")
endif()
add_test(NAME client_version COMMAND ${DRISCORD_CLIENT_TEST_RUNNER} --version)
set_tests_properties(client_version PROPERTIES
    TIMEOUT 30
    PASS_REGULAR_EXPRESSION "^Driscord [0-9]+\\.[0-9]+\\.[0-9]+"
    ENVIRONMENT "QT_LOGGING_RULES=qt.multimedia.symbolsresolver=false"
)

add_test(NAME client_help COMMAND ${DRISCORD_CLIENT_TEST_RUNNER} --help)
set_tests_properties(client_help PROPERTIES
    TIMEOUT 30
    PASS_REGULAR_EXPRESSION "Usage: driscord \\[options\\]"
)

# The one test of the QML compiled into the client (qrc:/qt/qml/driscord/):
# the window loads, with every type its screens reach, and quits. Any QML
# warning about our own files fails it.
add_test(NAME client_smoke COMMAND ${DRISCORD_CLIENT_TEST_RUNNER} --smoke-test)
set_tests_properties(client_smoke PROPERTIES
    # Off the host's PulseAudio, like NO_HOST_AUDIO: Qt Multimedia and the core
    # would otherwise wait on a stalled server.
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;HOME=${CMAKE_CURRENT_BINARY_DIR}/smoke-home;PULSE_SERVER=unix:/nonexistent/driscord-test"
    FAIL_REGULAR_EXPRESSION "qrc:/qt/qml/driscord/"
    LABELS "client;ui"
    TIMEOUT 60
)

if(UNIX AND NOT APPLE AND NOT ANDROID)
    add_test(NAME client_graphics_fallback
        COMMAND ${CMAKE_COMMAND} -DCLIENT=$<TARGET_FILE:driscord_client>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckGraphicsFallback.cmake)
    set_tests_properties(client_graphics_fallback PROPERTIES
        ENVIRONMENT "HOME=${CMAKE_CURRENT_BINARY_DIR}/graphics-fallback-home"
        FAIL_REGULAR_EXPRESSION "qrc:/qt/qml/driscord/"
        LABELS "client;ui"
        TIMEOUT 60)
endif()

add_test(NAME qml_colors_come_from_theme
    COMMAND ${CMAKE_COMMAND} -DQML_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../../qml
        -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckQmlColors.cmake)
set_tests_properties(qml_colors_come_from_theme PROPERTIES LABELS "client;ui" TIMEOUT 30)

add_test(NAME check_qml_plaintext
    COMMAND ${CMAKE_COMMAND} -DQML_DIR=${CMAKE_CURRENT_SOURCE_DIR}/../../qml
        -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckQmlPlainText.cmake)
set_tests_properties(check_qml_plaintext PROPERTIES LABELS "client;ui;security" TIMEOUT 30)

add_test(NAME ui_contract_parity
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_ui_contract.py --self-test)
set_tests_properties(ui_contract_parity PROPERTIES LABELS "client;ui" TIMEOUT 30)

add_test(NAME qml_perf_rules
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_qml_perf.py --self-test --strict-allowlist)
set_tests_properties(qml_perf_rules PROPERTIES LABELS "client;ui" TIMEOUT 30)

add_test(NAME cpp_ui_blocking
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_cpp_ui_blocking.py --self-test --strict-allowlist)
set_tests_properties(cpp_ui_blocking PROPERTIES LABELS "client;ui" TIMEOUT 30)

# The app's QML runs here from the source tree, each file registered as a
# type of the driscord module (tst_qml_components.cpp), against the mocks of
# its C++ singletons; a model a later QML test needs links in through
# DRISCORD_QML_TEST_MODEL_SOURCES (relative to app/).
set(DRISCORD_QML_TEST_MODEL_SOURCES
    app/QmlEnums.cpp
    app/QmlEnums.h
    data/ChatFeedModel.cpp
    calls/BroadcastTiles.cpp
    calls/BroadcastTiles.h
    app/LanguageSettings.cpp
    settings/SettingsSearchEntry.cpp
    settings/SettingsSearchMatcher.cpp
    settings/SettingsSearchModel.cpp
    settings/SettingsSearchViewport.cpp
    spaces/SpaceAvatars.cpp
    spaces/SpaceAvatars.h
    spaces/SpaceCanvas.cpp
    spaces/SpaceDepthScene.cpp
    spaces/SpaceCanvas.h
    spaces/SpaceEditSession.cpp
    spaces/SpaceEditSession.h
    spaces/SpacesScene.cpp
    spaces/SpacesWalls.cpp
    spaces/SpacesDocuments.cpp
    media/AttachmentMediaPlayer.cpp
    api/ApiClient.cpp
    api/JsonDecoder.cpp
    api/ServerRoute.cpp
    storage/DocumentFiles.cpp
    storage/BrowserAvatarPicker.cpp
    storage/BrowserAvatarPicker.h
    activities/ActivityBrowserPolicy.cpp
    activities/authorization/ActivityAuthorization.cpp
    activities/authorization/BrowserSessionAuthorization.cpp
    window/StreamWindow.cpp
    window/StreamWindow.h
    window/NativeResizePump.cpp
    window/NativeResizePump.h
    window/OverlaySettings.cpp
    window/OverlayWindow.cpp
    window/OverlayWindow.h
    calls/Participants.cpp
    calls/StreamStats.cpp
    calls/OverlayParticipants.cpp
    calls/TileControls.cpp
    calls/TileTint.cpp
    calls/Tiles.cpp
    calls/VoiceMode.h
    calls/CoreVoiceMode.cpp
    media/FusedVideoMaterial.cpp
    media/FusedVideoOutput.cpp
    media/VideoSinkIds.cpp
    media/VideoSinks.cpp
    media/VideoFrames.cpp
    data/Emoji.cpp
    data/GifSearch.cpp
    data/RecordModel.cpp
    data/UserModels.cpp
    data/VoiceChannels.cpp
    media/CaptureTargets.cpp
    media/ThumbnailProvider.cpp
    session/FormRules.cpp
    ui/Keybinds.cpp)
list(TRANSFORM DRISCORD_QML_TEST_MODEL_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/../../app/")
file(GLOB DRISCORD_QML_TEST_MOCKS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/mocks/Mock*.h")
add_executable(tst_qml_components
    mocks/MockActivities.cpp
    mocks/MockCefActivityBrowser.cpp
    mocks/MockCall.cpp
    mocks/MockMessages.cpp
    mocks/MockSoundboard.cpp
    support/network_canary_fixture.h
    support/network_canary_fixture.cpp
    tst_qml_components.cpp
    ${DRISCORD_QML_TEST_MOCKS}
    ${DRISCORD_QML_TEST_MODEL_SOURCES})
qt_add_resources(tst_qml_components "qml_test_translations"
    PREFIX "/translations" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../translations"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/driscord_ru.qm")
set(qml_test_icons ${DRISCORD_CLIENT_ICONS})
list(TRANSFORM qml_test_icons PREPEND "${CMAKE_SOURCE_DIR}/client/")
qt_add_resources(tst_qml_components "test_icons"
    PREFIX "/icons" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/icons"
    FILES ${qml_test_icons})
file(GLOB qml_test_emoji CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/emoji/svg/*.svg")
qt_add_resources(tst_qml_components "test_emoji"
    PREFIX "/emoji" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/emoji"
    FILES ${qml_test_emoji} "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/emoji/emoji.tsv")
file(GLOB qml_test_space_assets CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/spaces/*.png")
qt_add_resources(tst_qml_components "test_space_assets"
    PREFIX "/spaces" BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../resources/spaces"
    FILES ${qml_test_space_assets})

target_include_directories(tst_qml_components PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../app
    ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(tst_qml_components PRIVATE ${CLIENT_TEST_WARNING_FLAGS})
target_compile_definitions(tst_qml_components PRIVATE
    QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml"
    DRISCORD_QML_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../qml")
target_link_libraries(tst_qml_components PRIVATE Qt6::QuickTest Qt6::Quick Qt6::Network Qt6::WebSockets Qt6::Multimedia Qt6::MultimediaPrivate driscord_core
    driscord_api driscord_update driscord_video_shaders driscord::google_webrtc)
driscord_configure_overlay(tst_qml_components)
if(WIN32)
    target_link_libraries(tst_qml_components PRIVATE user32 comctl32 dwmapi)
endif()
# Keep the executable runnable without -input for a full, single-process check.
set(DRISCORD_QML_SHARDS_settings_search 4)
set(DRISCORD_QML_SHARDS_layout_contracts 4)
set(DRISCORD_QML_SHARDS_layout_contracts_extended 4)
set(DRISCORD_QML_SHARDS_chat 2)
set(DRISCORD_QML_SHARDS_calls 2)
set(DRISCORD_QML_SHARDS_servers 2)
file(GLOB qml_suites CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_*.qml")
foreach(suite IN LISTS qml_suites)
    get_filename_component(name "${suite}" NAME_WE)
    string(REGEX REPLACE "^tst_" "" name "${name}")
    if(DEFINED DRISCORD_QML_SHARDS_${name})
        set(shards ${DRISCORD_QML_SHARDS_${name}})
        math(EXPR last_shard "${shards} - 1")
        foreach(shard_index RANGE ${last_shard})
            set(test_name "tst_qml_components.${name}.${shard_index}")
            add_test(NAME "${test_name}" COMMAND tst_qml_components -input "${suite}")
            set(shard_env "DRISCORD_QML_SHARD_COUNT=${shards};DRISCORD_QML_SHARD_INDEX=${shard_index}")
            if(name STREQUAL "layout_contracts" OR name STREQUAL "layout_contracts_extended"
               OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (name STREQUAL "settings_search" OR name STREQUAL "calls")))
                # Work around Qt 6.11 QV4 JIT GC pointer crash under heavy repeated QML tree teardown.
                list(APPEND shard_env "QV4_FORCE_INTERPRETER=1")
            endif()
            set_tests_properties("${test_name}" PROPERTIES
                LABELS "client;ui"
                TIMEOUT 600
                COST 100
                ENVIRONMENT "${shard_env}")
        endforeach()
    else()
        add_test(NAME "tst_qml_components.${name}" COMMAND tst_qml_components -input "${suite}")
        set(suite_cost 20)
        if(name STREQUAL "settings")
            set(suite_cost 45)
        endif()
        set_tests_properties("tst_qml_components.${name}" PROPERTIES LABELS "client;ui" TIMEOUT 600 COST ${suite_cost})
    endif()
endforeach()
