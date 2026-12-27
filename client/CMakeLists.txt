# The client: its REST module (api/, driscord_api, over shared/api), its core
# without Qt (core/, driscord_core and the libraries beside it) and, with BUILD_QT_CLIENT, the Qt/QML application over it
# (app/, qml/, resources/, packaging/) with the application's tests
# (tests/app). The core's own tests (tests/core) are added by the root,
# since the server-only trees run its pure-logic units too.
add_subdirectory(api)
add_subdirectory(core)
include("${CMAKE_SOURCE_DIR}/cmake/deps/Dseg.cmake")

if(NOT BUILD_QT_CLIENT)
    return()
endif()

set(DRISCORD_MAC_PRINCIPAL_CLASS DriscordCefApplication)

include(GNUInstallDirs)
find_package(Qt6 6.11 REQUIRED COMPONENTS Core Quick QuickControls2 Network WebSockets Widgets QuickDialogs2 Multimedia)
find_package(Qt6 REQUIRED COMPONENTS MultimediaPrivate)
if(WIN32)
    find_package(Qt6 REQUIRED COMPONENTS ZlibPrivate)
    set(DRISCORD_LOG_ZLIB Qt6::ZlibPrivate)
else()
    find_package(ZLIB REQUIRED)
    set(DRISCORD_LOG_ZLIB ZLIB::ZLIB)
endif()
qt_standard_project_setup(REQUIRES 6.5)
include("${CMAKE_SOURCE_DIR}/cmake/deps/NativeKeychain.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/OverlayWindow.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/VideoShaders.cmake")
driscord_add_video_shaders()

# One block per folder of app/.
set(CLIENT_SOURCES
    app/app/main.cpp
    app/app/AndroidCallService.cpp
    app/app/AndroidCallService.h
    app/app/AppConfig.cpp
    app/app/AppearanceSettings.cpp
    app/app/AppearanceSettings.h
    app/app/Application.cpp
    app/app/ServerSelection.cpp
    app/app/ServerSelection.h
    app/app/Application.h
    app/app/Guarded.h
    app/app/InviteActivation.cpp
    app/app/InviteActivation.h
    app/app/InviteProtocol.cpp
    app/app/InviteProtocol.h
    app/app/InviteUrlEvents.cpp
    app/app/InviteUrlEvents.h
    app/app/LanguageSettings.cpp
    app/app/LanguageSettings.h
    app/app/LinuxInviteProtocol.cpp
    app/app/LinuxInviteProtocol.h
    app/app/MacInviteProtocol.cpp
    app/app/MacInviteProtocol.h
    app/app/Logging.cpp
    app/app/ProcessMemory.cpp
    app/app/ProcessMemory.h
    app/app/SystemInfo.cpp
    app/app/SystemInfo.h
    app/app/LogArchive.cpp
    app/app/LogArchive.h
    app/app/CrashSentinel.cpp
    app/app/LogExporter.cpp
    app/app/LogExporter.h
    app/app/LocalProfile.cpp
    app/app/NetworkWatcher.cpp
    app/app/Notices.cpp
    app/app/Notices.h
    app/app/QmlEnums.cpp
    app/app/QmlEnums.h
    app/app/SleepBlocker.cpp
    app/app/SleepBlocker.h
    app/app/Timers.cpp
    app/app/Timers.h
    app/app/UiResponsivenessMonitor.cpp
    app/app/UiResponsivenessMonitor.h

    app/bench/BenchRunner.cpp
    app/bench/BenchRunner.h

    app/testing/TestControlServer.cpp
    app/testing/TestControlServer.h

    app/spaces/SpacesDocuments.cpp
    app/spaces/SpacesDocuments.h
    app/spaces/SpaceAvatars.cpp
    app/spaces/SpaceAvatars.h
    app/spaces/SpaceCanvas.cpp
    app/spaces/SpaceCanvas.h
    app/spaces/SpaceDepthScene.cpp
    app/spaces/SpaceEditSession.cpp
    app/spaces/SpaceEditSession.h
    app/spaces/SpacesScene.cpp
    app/spaces/SpacesWalls.cpp
    app/spaces/SpacesScene.h
    app/spaces/SpacesResourceCache.cpp
    app/spaces/SpacesResourceCache.h

    app/api/ApiClient.cpp
    app/api/JsonDecoder.cpp
    app/api/QtGatewaySocket.cpp
    app/api/ServerRoute.cpp
    app/api/CallProxyRoute.cpp
    app/storage/ProxyProfiles.cpp
    app/api/ProxyVersions.cpp
    app/api/ProxyVersions.h
    app/api/ProxyArchive.cpp
    app/api/ProxyLink.cpp
    app/api/ProxyManager.cpp
    app/api/ProxyManager.h
    app/api/ProxyTunnel.cpp
    app/api/ProxyTunnel.h
    app/api/CallProxyCheck.cpp
    app/api/CallProxyCheck.h

    app/activities/Activities.h
    app/activities/Activities.cpp
    app/activities/ActivitySession.h
    app/activities/ActivitySession.cpp
    app/activities/ActivityPresentation.h
    app/activities/ActivityPresentation.cpp
    app/activities/ActivityPageRequests.h
    app/activities/ActivityPageRequests.cpp
    app/activities/ActivityBridge.h
    app/activities/ActivityBridge.cpp
    app/activities/ActivityBrowserPolicy.h
    app/activities/ActivityBrowserPolicy.cpp

    app/activities/cef/CefActivityBrowser.h
    app/activities/cef/CefActivityBrowser.cpp
    app/activities/cef/CefActivityFrames.h
    app/activities/cef/CefActivityFrames.cpp
    app/activities/cef/CefActivityRuntime.h
    app/activities/cef/CefActivityRuntime.cpp
    app/activities/cef/CefActivitySmoke.cpp

    app/activities/authorization/ActivityAuthorization.h
    app/activities/authorization/ActivityAuthorization.cpp
    app/activities/authorization/BrowserSessionAuthorization.h
    app/activities/authorization/BrowserSessionAuthorization.cpp

    app/activities/runtime/ActivityRuntimeBroker.h
    app/activities/runtime/ActivityRuntimeBroker.cpp

    app/settings/SettingsSearchEntry.cpp
    app/settings/SettingsSearchEntry.h
    app/settings/SettingsSearchMatcher.cpp
    app/settings/SettingsSearchMatcher.h
    app/settings/SettingsSearchModel.cpp
    app/settings/SettingsSearchModel.h
    app/settings/SettingsSearchViewport.cpp
    app/settings/SettingsSearchViewport.h

    app/storage/Aead.cpp
    app/storage/NativeKeychain.cpp
    app/storage/SecretStore.cpp
    app/storage/SecretStore.h
    app/storage/SecretStoreOrigin.cpp
    app/storage/SecureStoreWorker.cpp
    app/storage/SecureStoreWorker.h
    app/storage/EncryptedCache.cpp
    app/storage/EncryptedCache.h
    app/storage/SessionCache.cpp
    app/storage/SessionCache.h
    app/storage/DocumentFiles.cpp
    app/storage/DocumentFiles.h
    app/storage/BrowserAvatarPicker.cpp
    app/storage/BrowserAvatarPicker.h
    app/storage/ActivitySettingsStore.cpp
    app/storage/AudioSettingsStore.cpp
    app/storage/VideoSettingsStore.cpp

    app/session/AuthManager.cpp
    app/session/AuthManager.h
    app/session/FormRules.cpp
    app/session/Profile.cpp
    app/session/Session.cpp
    app/session/SessionCalls.cpp
    app/session/SessionPreviews.cpp
    app/session/SessionSpaces.cpp

    app/window/DesktopNotifications.cpp
    app/window/DesktopNotifications.h
    app/window/SystemTray.cpp
    app/window/SystemTray.h
    app/window/TrayStyle.cpp
    app/window/TrayStyle.h
    app/window/StreamWindow.cpp
    app/window/StreamWindow.h
    app/window/NativeResizePump.cpp
    app/window/NativeResizePump.h
    app/window/OverlaySettings.cpp
    app/window/OverlaySettings.h
    app/window/OverlayWindow.cpp
    app/window/OverlayWindow.h

    app/data/AvatarImageProvider.cpp
    app/data/AvatarImageProvider.h
    app/data/AttachmentCache.cpp
    app/data/ChatFeedModel.cpp
    app/data/Directory.cpp
    app/data/DirectoryInvites.cpp
    app/data/DirectoryInvites.h
    app/data/DirectoryMembers.cpp
    app/data/DirectoryMembers.h
    app/data/Emoji.cpp
    app/data/Gateway.cpp
    app/data/GifSearch.cpp
    app/data/MessageMedia.cpp
    app/data/MessageMedia.h
    app/data/Messages.cpp
    app/data/MessageTimeline.cpp
    app/data/MessageTimeline.h
    app/data/RecordModel.cpp
    app/data/UserDirectory.cpp
    app/data/UserModels.cpp
    app/data/VoiceChannels.cpp
    app/data/VoiceRooms.cpp

    app/calls/Call.cpp
    app/calls/MediaDiagnostics.cpp
    app/calls/MediaDiagnostics.h
    app/calls/CallBackend.cpp
    app/calls/CallEngine.cpp
    app/calls/CoreVoiceMode.h
    app/calls/CoreVoiceMode.cpp
    app/calls/QtSignalingSocket.cpp
    app/calls/VoiceMode.h
    app/calls/Participants.cpp
    app/calls/OverlayParticipants.cpp
    app/calls/OverlayParticipants.h
    app/calls/Tiles.cpp
    app/calls/BroadcastTiles.cpp
    app/calls/BroadcastTiles.h
    app/calls/TileControls.cpp
    app/calls/TileTint.cpp
    app/calls/StreamStats.cpp
    app/calls/StreamStatsSource.h

    app/media/AudioEngine.cpp
    app/media/AttachmentMediaPlayer.cpp
    app/media/AttachmentMediaPlayer.h
    app/media/AudioEngine.h
    app/media/Soundboard.cpp
    app/media/Soundboard.h
    app/media/CameraController.cpp
    app/media/CameraEffects.cpp
    app/media/CameraEffects.h
    app/media/CameraFrames.cpp
    app/media/CaptureTargets.cpp
    app/media/LocalMedia.cpp
    app/media/LocalMedia.h
    app/media/PreviewImages.cpp
    app/media/ThumbnailProvider.cpp
    app/media/FusedVideoMaterial.cpp
    app/media/FusedVideoMaterial.h
    app/media/FusedVideoOutput.cpp
    app/media/FusedVideoOutput.h
    app/media/VideoFrameTarget.h
    app/media/VideoSinks.cpp
    app/media/VideoSinks.h
    app/media/VideoFrames.cpp
    app/media/VideoSinkIds.cpp

    app/ui/AvatarTintProvider.cpp
    app/ui/AvatarTintProvider.h
    app/ui/Keybinds.cpp
    app/ui/Keybinds.h

    app/update/FilesystemPath.h
    app/update/FilesystemPath.cpp
    app/update/UpdateManager.cpp
    app/update/UpdateManager.h
)

set(DRISCORD_BENCH_QML qml/bench/BenchWindow.qml)

if(TARGET driscord_cef)
    list(APPEND CLIENT_SOURCES
        app/activities/cef/CefActivityKeyboard.h
        app/activities/cef/CefActivityKeyboard.cpp)
endif()

if(NOT ANDROID AND NOT IOS)
    list(APPEND CLIENT_SOURCES
        app/activities/cef/CefActivityProcess.cpp
        app/activities/cef/ActivityVideoFrame.cpp
        app/activities/cef/CefActivityGpuFrames.h
        app/activities/cef/CefActivityGpuPool.h)
    if(APPLE)
        list(APPEND CLIENT_SOURCES
            app/activities/cef/CefActivityNativeMac.mm
            app/activities/cef/CefActivityGpuFrames_mac.mm)
        set_source_files_properties(app/activities/cef/CefActivityGpuFrames_mac.mm
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    elseif(WIN32)
        list(APPEND CLIENT_SOURCES app/activities/cef/CefActivityGpuFrames_win.cpp)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND CLIENT_SOURCES app/activities/cef/CefActivityGpuFrames_linux.cpp)
    endif()
endif()
if(WIN32)
    # CEF's sandbox bootstrap loads the sibling client DLL.
    qt_add_library(driscord_client SHARED ${CLIENT_SOURCES})
    include("${CMAKE_SOURCE_DIR}/cmake/packaging/WindowsBranding.cmake")
    driscord_add_windows_brand(driscord_client "${DRISCORD_CLIENT_APP_NAME}")
    set(_driscord_qml_plugin_option NO_PLUGIN
        OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/driscord")
else()
    qt_add_executable(driscord_client ${CLIENT_SOURCES})
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(OpenGL REQUIRED COMPONENTS EGL)
    target_link_libraries(driscord_client PRIVATE OpenGL::EGL)
endif()
qt_add_resources(driscord_client "translations"
    PREFIX "/translations" BASE translations
    FILES translations/driscord_ru.qm)
driscord_configure_overlay(driscord_client)

set_source_files_properties(qml/Keyboard.qml qml/Platform.qml qml/Theme.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
if(ANDROID OR IOS)
    set(DRISCORD_ACTIVITY_HOST_QML qml/mobile/ActivityHost.qml)
    set_source_files_properties(${DRISCORD_ACTIVITY_HOST_QML}
        PROPERTIES QT_RESOURCE_ALIAS qml/activities/ActivityHost.qml)
else()
    set(DRISCORD_ACTIVITY_HOST_QML qml/activities/ActivityHost.qml)
    set(DRISCORD_ACTIVITY_AUTHORIZATION_QML qml/activities/ActivityAuthorizationWindow.qml)
    set(DRISCORD_CEF_ACTIVITY_HOST_QML
        qml/activities/CefActivityHost.qml
        qml/activities/CefActivityFileDialog.qml)
endif()
if(ANDROID)
    target_link_libraries(driscord_client PRIVATE log)
    if(NOT EXISTS "${DRISCORD_WEBRTC_ANDROID_JAR}")
        message(FATAL_ERROR
            "Android audio requires the Java archive from the Google WebRTC SDK: ${DRISCORD_WEBRTC_ANDROID_JAR}")
    endif()
    set(_driscord_android_package_dir "${CMAKE_CURRENT_BINARY_DIR}/android-package")
    configure_file(packaging/android/AndroidManifest.xml
        "${_driscord_android_package_dir}/AndroidManifest.xml" @ONLY)
    foreach(_driscord_android_package_file IN ITEMS
            res/drawable/ic_launcher.xml
            res/drawable/ic_launcher_foreground.xml
            res/mipmap-anydpi-v26/ic_launcher.xml
            res/mipmap-anydpi-v33/ic_launcher.xml
            res/values/ic_launcher.xml
            res/xml/update_paths.xml
            src/org/webrtc/audio/DriscordAudioRouting.java
            src/org/driscord/client/ApkInstaller.java
            src/org/driscord/client/CallActivity.java
            src/org/driscord/client/CallService.java
            src/org/driscord/client/LegacySession.java)
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/android/${_driscord_android_package_file}"
            "${_driscord_android_package_dir}/${_driscord_android_package_file}" COPYONLY)
    endforeach()
    # Qt's Gradle template includes jars from libs/ in the package sources.
    configure_file("${DRISCORD_WEBRTC_ANDROID_JAR}"
        "${_driscord_android_package_dir}/libs/libwebrtc.jar" COPYONLY)
    configure_file("${QT6_INSTALL_PREFIX}/src/android/templates/build.gradle"
        "${_driscord_android_package_dir}/build.gradle" COPYONLY)
    # Gradle's strip step corrupts the LOAD segment offsets of these prepared libraries.
    # Enable compressed native libraries (useLegacyPackaging) and prune the unused
    # QQC2 styles from DRISCORD_QT_PRUNED_STYLES (the client uses Basic only).
    include("${CMAKE_SOURCE_DIR}/cmake/packaging/QtPrune.cmake")
    set(_driscord_android_pruned_groovy)
    foreach(_driscord_style IN LISTS DRISCORD_QT_PRUNED_STYLES)
        list(APPEND _driscord_android_pruned_groovy "'${_driscord_style}'")
    endforeach()
    string(JOIN ", " _driscord_android_pruned_groovy ${_driscord_android_pruned_groovy})
    file(APPEND "${_driscord_android_package_dir}/build.gradle" "
android {
    packaging {
        jniLibs {
            useLegacyPackaging = true
            keepDebugSymbols.addAll([
                '**/libavformat.so',
                '**/libcrypto_3.so',
                '**/libssl_3.so'
            ])
        }
    }
}

def driscordPruneUnusedQtStyles = tasks.register('pruneUnusedQtStyles') {
    doLast {
        def prunedStyles = [${_driscord_android_pruned_groovy}]
        def libsDir = file('libs')
        if (libsDir.exists()) {
            fileTree(dir: libsDir, include: ['**/*.so']).each { f ->
                if (prunedStyles.any { s ->
                    f.name.startsWith(\"libQt6QuickControls2\${s}\") ||
                    f.name.startsWith(\"libqml_QtQuick_Controls_\${s}\")
                }) {
                    f.delete()
                }
            }
        }
        prunedStyles.each { s ->
            delete(file(\"assets/android_rcc_bundle/qml/QtQuick/Controls/\${s}\"))
            delete(file(\"assets/qml/QtQuick/Controls/\${s}\"))
        }
        def libsXml = file('res/values/libs.xml')
        if (libsXml.exists()) {
            def lines = libsXml.readLines('UTF-8').findAll { line ->
                !prunedStyles.any { s ->
                    line.contains(\"Qt6QuickControls2\${s}\") ||
                    line.contains(\"qml_QtQuick_Controls_\${s}\")
                }
            }
            libsXml.setText(lines.join('\\n') + '\\n', 'UTF-8')
        }
    }
}
tasks.configureEach {
    if (name == 'preBuild') {
        dependsOn(driscordPruneUnusedQtStyles)
    }
}
")
    unset(_driscord_android_pruned_groovy)
    unset(_driscord_style)
    string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$" _driscord_version_core "${DRISCORD_VERSION_CORE}")
    math(EXPR _driscord_android_version_code
        "${CMAKE_MATCH_1} * 1000000 + ${CMAKE_MATCH_2} * 1000 + ${CMAKE_MATCH_3}")
    if(_driscord_android_version_code LESS 1)
        set(_driscord_android_version_code 1)
    endif()
    set_target_properties(driscord_client PROPERTIES
        QT_ANDROID_PACKAGE_SOURCE_DIR "${_driscord_android_package_dir}"
        QT_ANDROID_PACKAGE_NAME "${DRISCORD_CLIENT_APPLICATION_ID}"
        QT_ANDROID_APP_NAME "${DRISCORD_CLIENT_APP_NAME}"
        QT_ANDROID_VERSION_NAME "${DRISCORD_VERSION_DISPLAY}"
        QT_ANDROID_VERSION_CODE ${_driscord_android_version_code}
        QT_ANDROID_MIN_SDK_VERSION 28
        QT_ANDROID_TARGET_SDK_VERSION 36)
    include("${CMAKE_SOURCE_DIR}/cmake/deps/AndroidOpenSSL.cmake")
    driscord_deploy_android_openssl(driscord_client)
endif()

# One block per folder of qml/. Every file reaches the others, whatever their
# folder, through `import driscord`.
qt_add_qml_module(driscord_client
    ${_driscord_qml_plugin_option}
    URI driscord
    VERSION 1.0
    # The models QML takes as objects (the call's Participants, a
    # Connections target) derive from QAbstractListModel, which qmllint
    # finds in QtQml.Models; a C++ property of type QColor (TileTint) is
    # QtQuick's `color`.
    DEPENDENCIES QtQml.Models QtQuick QtMultimedia
    QML_FILES
        qml/Keyboard.qml
        qml/Main.qml
        qml/Platform.qml
        qml/Theme.qml

        qml/mobile/MobileChatRow.qml
        qml/mobile/MobileHome.qml
        qml/mobile/MobileSettingsHome.qml
        qml/mobile/MobileServer.qml
        qml/mobile/MobileSlide.qml

        qml/spaces/SpaceAvatar.qml
        qml/spaces/SpaceEditor.qml
        qml/spaces/SpaceActivityBadge.qml
        qml/spaces/SpaceWallPanel.qml
        qml/spaces/SpaceBlockPalette.qml
        qml/spaces/SpaceFloorControls.qml
        qml/spaces/SpaceEffectsPalette.qml
        qml/spaces/SpaceRoomPanel.qml
        qml/spaces/SpaceRoomColorPicker.qml
        qml/spaces/SpaceObjectPalette.qml
        qml/spaces/SpaceObjectSlots.qml
        qml/spaces/SpaceObjectCard.qml
        qml/spaces/SpaceObjectInspector.qml
        qml/spaces/SpaceCameraControls.qml
        qml/spaces/SpaceView.qml
        qml/spaces/SpaceDepthMask.qml
        qml/spaces/SpaceMonitor.qml
        qml/spaces/SpacesWindow.qml

        qml/ui/AppearanceWallpaper.qml
        qml/ui/AvatarBox.qml
        qml/ui/AvatarOrnament.qml
        qml/ui/Banner.qml
        qml/ui/ClassicBevel.qml
        qml/ui/ClassicLed.qml
        qml/ui/CollapsibleSection.qml
        qml/ui/ColorPicker.qml
        qml/ui/ColorSelectionPanel.qml
        qml/ui/DisplayNameText.qml
        qml/ui/ProfileOrnament.qml
        qml/ui/ConnectionServerSelector.qml
        qml/ui/DiscordButton.qml
        qml/ui/DiscordCheckBox.qml
        qml/ui/DiscordComboBox.qml
        qml/ui/DiscordDialog.qml
        qml/ui/DiscordPopup.qml
        qml/ui/PlainToolTip.qml
        qml/ui/DiscordScrollBar.qml
        qml/ui/DiscordListScrollBar.qml
        qml/ui/DiscordSlider.qml
        qml/ui/DiscordSwitch.qml
        qml/ui/DiscordTextField.qml
        qml/ui/SelectableLabel.qml
        qml/ui/SelectableText.qml
        qml/ui/Divider.qml
        qml/ui/GlowBlob.qml
        qml/ui/IconBox.qml
        qml/ui/IconButton.qml
        qml/ui/PictureInPicture.qml
        qml/ui/LevelMeterBar.qml
        qml/ui/LineChart.qml
        qml/ui/LivePill.qml
        qml/ui/SettingCaption.qml
        qml/ui/SettingRow.qml
        qml/ui/SettingText.qml
        qml/ui/StatRow.qml
        qml/ui/SurfaceEnterTransition.qml
        qml/ui/SurfaceExitTransition.qml
        qml/ui/ZoomArea.qml

        qml/bench/BenchPattern.qml
        ${DRISCORD_BENCH_QML}

        qml/session/LoginScreen.qml
        qml/session/MainScreen.qml
        qml/session/MessageNotifications.qml
        qml/session/SelfPanel.qml
        qml/session/WelcomePage.qml

        qml/servers/ChannelList.qml
        qml/servers/ChannelSettingsDialog.qml
        qml/servers/MediaSettingsFields.qml
        qml/servers/ChannelPermissionEditor.qml
        qml/servers/ChannelGeneralSearchDefinition.qml
        qml/servers/ChannelMediaSearchDefinition.qml
        qml/servers/ChannelPermissionSearchDefinition.qml
        qml/servers/RolePermissionList.qml
        qml/servers/ServerMemberDialog.qml
        qml/servers/ServerSettingsDialog.qml
        qml/servers/ServerMediaTemplateSearchDefinition.qml
    qml/servers/ServerInvitesSearchDefinition.qml
    qml/servers/ServerMembersSearchDefinition.qml
    qml/servers/RolePermissionSearchDefinition.qml
    qml/servers/ServerRolesSearchDefinition.qml
    qml/servers/ServerTagSearchDefinition.qml
    qml/servers/ServerOverviewSearchDefinition.qml
        qml/servers/CreateChannelDialog.qml
        qml/servers/CreateServerDialog.qml
        qml/servers/InviteUsersDialog.qml
        qml/servers/ServerInvitesPanel.qml
        qml/servers/ServerOverviewPanel.qml
        qml/servers/AppearanceAccentField.qml
        qml/servers/ServerTagPanel.qml
        qml/servers/ServerIcon.qml
        qml/servers/ServerTagBadge.qml
        qml/servers/ServerTagIcon.qml
        qml/servers/JoinByInviteDialog.qml
        qml/servers/PublicServersDialog.qml
        qml/servers/MemberRow.qml
        qml/servers/ServerMembersPanel.qml
        qml/servers/ServerColumn.qml
        qml/servers/ServerPreview.qml
        qml/servers/Sidebar.qml

        qml/calls/CameraDialog.qml
        qml/calls/CallActionBar.qml
        qml/calls/CallStage.qml
        qml/calls/ClassicCrtOverlay.qml
        qml/calls/BroadcastPictureInPicture.qml
        qml/calls/ContentPanel.qml
        qml/calls/VoiceChannelPreview.qml
        qml/calls/VoiceChatPanel.qml
        qml/calls/MediaTile.qml
        qml/calls/StreamViewers.qml
        qml/calls/StreamPreview.qml
        qml/calls/StreamPreviewContent.qml
        qml/calls/VideoSurface.qml
        qml/calls/ParticipantMenu.qml
        qml/calls/PokeDialog.qml
        qml/calls/ShareDialog.qml
        qml/calls/StreamStatsOverlay.qml
        qml/calls/VoiceStatsPopup.qml
    qml/calls/VoiceStatusPanel.qml
    qml/calls/SoundboardPopup.qml
        qml/calls/VoiceOverlay.qml

        ${DRISCORD_ACTIVITY_HOST_QML}
        ${DRISCORD_CEF_ACTIVITY_HOST_QML}
        qml/activities/ActivityChip.qml
        qml/activities/ActivityPanel.qml
        qml/activities/ActivityAudioButton.qml
        qml/activities/ActivityPreviewContent.qml
        qml/activities/ActivityPicker.qml

        ${DRISCORD_ACTIVITY_AUTHORIZATION_QML}

        qml/chat/AnimationAttachment.qml
        qml/chat/AttachmentFrame.qml
        qml/chat/AttachmentPlayer.qml
        qml/chat/AudioAttachment.qml
        qml/chat/ChannelCard.qml
        qml/chat/ChatInput.qml
        qml/chat/ChatView.qml
        qml/chat/Composer.qml
        qml/chat/DeleteMessageDialog.qml
        qml/chat/DirectList.qml
        qml/chat/EmojiPicker.qml
        qml/chat/FileAttachment.qml
        qml/chat/GifPicker.qml
        qml/chat/GifStar.qml
        qml/chat/GifThumb.qml
        qml/chat/GroupConversationDialog.qml
        qml/chat/GroupMembersPanel.qml
        qml/chat/ImageAttachment.qml
        qml/chat/InviteCard.qml
        qml/chat/Lightbox.qml
        qml/chat/LinkConfirmDialog.qml
        qml/chat/LinkedGif.qml
        qml/chat/MessageMenu.qml
        qml/chat/ForwardMessageDialog.qml
        qml/chat/MessageRow.qml
        qml/chat/NewDirectDialog.qml
        qml/chat/PlaybackControls.qml
        qml/chat/RoundedClip.qml
        qml/chat/SaveAsDialog.qml
        qml/chat/SaveAttachmentButton.qml
        qml/chat/VideoAttachment.qml

        qml/settings/AccountSettingsPage.qml
        qml/settings/ProfileAppearanceDialog.qml
        qml/settings/ProfileAppearanceSettingsPage.qml
        qml/settings/AppearanceControls.qml
        qml/settings/AppearancePreview.qml
    qml/settings/AccountSettingsSearchDefinition.qml
        qml/settings/AudioSettingsPage.qml
    qml/settings/AudioSettingsSearchDefinition.qml
        qml/settings/AvatarCropDialog.qml
        qml/settings/CameraBackgroundControls.qml
    qml/settings/CameraBackgroundSearchDefinition.qml
        qml/settings/CallProxyDialog.qml
        qml/settings/ProxyRadio.qml
        qml/settings/ProxyVersionsDialog.qml
        qml/settings/GeneralSettingsPage.qml
    qml/settings/GeneralSettingsSearchDefinition.qml
        qml/settings/InputSensitivityMeter.qml
        qml/settings/KeybindsSettingsPage.qml
    qml/settings/KeybindsSettingsSearchDefinition.qml
        qml/settings/MessageNotificationSettings.qml
    qml/settings/MessageNotificationSearchDefinition.qml
        qml/settings/SettingsCard.qml
        qml/settings/SettingsDialog.qml
        qml/settings/SettingsPage.qml
        qml/settings/SettingsSearchAnchor.qml
        qml/settings/SettingsSearchField.qml
        qml/settings/SettingsSearchReason.qml
    qml/settings/SettingsSearchResults.qml
        qml/settings/SettingsSearchSession.qml
        qml/settings/UpdatePanel.qml
        qml/settings/UpdateSettingsPage.qml
    qml/settings/UpdateSettingsSearchDefinition.qml
        qml/settings/VideoSettingsPage.qml
    qml/settings/VideoSettingsSearchDefinition.qml
    # The root files' own directory is imported implicitly, where Theme.qml
    # would be a plain type without this qmldir: it keeps Theme a singleton
    # for them, from resources and from the source tree (tests).
    RESOURCES
        qml/qmldir
        qml/ui/ornaments.mjs
        qml/ui/avatar-art.mjs
        qml/ui/profile-art.mjs
)

set(DRISCORD_CLIENT_ICONS
        resources/icons/space.svg
        resources/icons/bell.svg
        resources/icons/erase.svg
        resources/icons/rotate-left.svg
        resources/icons/rotate-right.svg
        resources/icons/view-direction.svg
        resources/icons/volume.svg
        resources/icons/signal.svg
        resources/icons/proxy.svg
        resources/icons/eye.svg
        resources/icons/mic.svg
        resources/icons/mic-off.svg
        resources/icons/headphones.svg
        resources/icons/headphones-off.svg
        resources/icons/monitor.svg
        resources/icons/monitor-off.svg
        resources/icons/picture-in-picture.svg
        resources/icons/video.svg
        resources/icons/video-off.svg
        resources/icons/settings.svg
        resources/icons/x.svg
        resources/icons/phone.svg
        resources/icons/phone-off.svg
        resources/icons/pin.svg
        resources/icons/plus.svg
        resources/icons/check.svg
        resources/icons/check-check.svg
        resources/icons/clock.svg
        resources/icons/chevron-down.svg
        resources/icons/link.svg
        resources/icons/arrow-right.svg
        resources/icons/arrow-left.svg
        resources/icons/user-plus.svg
        resources/icons/user.svg
        resources/icons/chat.svg
        resources/icons/users.svg
        resources/icons/maximize.svg
        resources/icons/minimize.svg
        resources/icons/hash.svg
        resources/icons/plus-circle.svg
        resources/icons/pencil.svg
        resources/icons/trash.svg
        resources/icons/select-object.svg
        resources/icons/space-objects.svg
        resources/icons/space-walls.svg
        resources/icons/space-effects.svg
        resources/icons/move-object.svg
        resources/icons/mirror-object.svg
        resources/icons/more-horizontal.svg
        resources/icons/file.svg
        resources/icons/copy.svg
        resources/icons/text-cursor.svg
        resources/icons/circle-check.svg
        resources/icons/download.svg
        resources/icons/play.svg
        resources/icons/pause.svg
        resources/icons/skip-forward.svg
        resources/icons/skip-back.svg
        resources/icons/volume-x.svg
        resources/icons/search.svg
        resources/icons/user-x.svg
        resources/icons/user-minus.svg
        resources/icons/smile.svg
        resources/icons/star.svg
        resources/icons/star-filled.svg
        resources/icons/server-tag-shield.svg
        resources/icons/server-tag-star.svg
        resources/icons/server-tag-star-six.svg
        resources/icons/server-tag-menorah.svg
        resources/icons/server-tag-heart.svg
        resources/icons/server-tag-bolt.svg
        resources/icons/server-tag-crown.svg
        resources/icons/server-tag-leaf.svg
        resources/icons/server-tag-flame.svg
        resources/icons/server-tag-gem.svg
        resources/icons/server-tag-scroll.svg
        resources/icons/server-tag-shofar.svg
        resources/icons/server-tag-pomegranate.svg
        resources/icons/server-tag-olive-branch.svg
        resources/icons/server-tag-sword.svg
        resources/icons/server-tag-dragon.svg
        resources/icons/server-tag-potion.svg
        resources/icons/server-tag-staff.svg
        resources/icons/server-tag-castle.svg
        resources/icons/server-tag-rune.svg
        resources/icons/server-tag-tree.svg
        resources/icons/server-tag-mountain.svg
        resources/icons/server-tag-wave.svg
        resources/icons/server-tag-snowflake.svg
        resources/icons/server-tag-planet.svg
        resources/icons/server-tag-comet.svg
        resources/icons/server-tag-rocket.svg
        resources/icons/server-tag-satellite.svg
        resources/icons/server-tag-moon.svg
        resources/icons/server-tag-constellation.svg
        resources/icons/server-tag-chip.svg
        resources/icons/server-tag-terminal.svg
        resources/icons/server-tag-gear.svg
        resources/icons/server-tag-robot.svg
        resources/icons/server-tag-circuit.svg
        resources/icons/server-tag-antenna.svg
        resources/icons/server-tag-pizza.svg
        resources/icons/server-tag-burger.svg
        resources/icons/server-tag-sushi.svg
        resources/icons/server-tag-donut.svg
        resources/icons/server-tag-ice-cream.svg
        resources/icons/server-tag-coffee.svg
        resources/icons/music.svg
        resources/icons/paperclip.svg
        resources/icons/send.svg
        resources/icons/reply.svg
)
qt_add_resources(driscord_client "icons"
    PREFIX "/icons"
    BASE resources/icons
    FILES ${DRISCORD_CLIENT_ICONS})

# The Twemoji graphics (CC-BY 4.0, LICENSE-TWEMOJI-GRAPHICS.txt beside them)
# and their list, both from scripts/update_emoji.py: qrc:/emoji/svg/<graphic>.svg
# for message text and reactions, qrc:/emoji/emoji.tsv for the picker.
# Keep RCC at default (uncompressed for small SVGs) so outer solid bundle
# compressors (AppImage zstd, NSIS LZMA, ZIP/APK deflate) deduplicate shared
# SVG headers across all 3,947 files (1.1 MB vs 3.6 MB with per-file zlib).
file(GLOB DRISCORD_EMOJI_GRAPHICS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/emoji/svg/*.svg")
qt_add_resources(driscord_client "emoji"
    PREFIX "/emoji"
    BASE resources/emoji
    FILES ${DRISCORD_EMOJI_GRAPHICS} resources/emoji/emoji.tsv
)

qt_add_resources(driscord_client "appicon"
    PREFIX "/"
    BASE packaging/appimage
    FILES packaging/appimage/driscord.svg
)

qt_add_resources(driscord_client "activities"
    PREFIX "/activities"
    BASE resources/activities
    FILES resources/activities/relay-cef.js resources/activities/smoke-video.webm
)

file(GLOB spaces_assets CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/spaces/*.png")
qt_add_resources(driscord_client "spaces_assets"
    PREFIX "/spaces" BASE resources/spaces FILES ${spaces_assets})

# The generated QML type registration includes the headers that register
target_include_directories(driscord_client PRIVATE
    app
    app/activities
    app/activities/cef
    app/activities/authorization
    app/app
    app/bench
    app/calls
    app/data
    app/media
    app/settings
    app/ui
    app/update
    app/window
    app/session
    app/spaces
    app/storage
    "${CMAKE_BINARY_DIR}/generated")
if(WIN32 AND NOT CMAKE_HOST_WIN32)
    target_include_directories(driscord_client PRIVATE "${_driscord_cef_compat}")
endif()

if(MSVC)
    target_compile_options(driscord_client PRIVATE /W4)
else()
    target_compile_options(driscord_client PRIVATE -Wall -Wextra)
endif()

target_link_libraries(driscord_client PRIVATE
    driscord_api
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Network
    Qt6::WebSockets
    Qt6::Widgets
    Qt6::QuickDialogs2
    Qt6::Multimedia
    ${DRISCORD_LOG_ZLIB}
)
target_link_libraries(driscord_client PRIVATE
    native_keychain::native_keychain
    driscord::boringssl_headers
    dseg::dseg
    driscord::google_webrtc
    driscord_core
    driscord_update
    driscord_video_shaders
    Qt6::MultimediaPrivate)
if(WIN32)
    target_link_libraries(driscord_client PRIVATE d3d11 dxgi d3dcompiler)
endif()
if(NOT ANDROID AND NOT IOS)
    driscord_stage_cef_activities(driscord_client)
endif()

target_compile_definitions(driscord_client PRIVATE
    DRISCORD_ALLOW_LOCAL_ACTIVITIES=$<BOOL:${DRISCORD_ALLOW_LOCAL_ACTIVITIES}>)

if(WIN32)
    target_link_libraries(driscord_client PRIVATE user32 shell32 comctl32 dwmapi)
endif()

# Qt asks macOS for the camera and the microphone through these plugins, which
# the Qt kit ships static only: without one the permission reads as denied and
# never prompts. Their request code is linked only for a target marked as having
# the usage description; Qt marks it by reading MACOSX_BUNDLE_INFO_PLIST with
# PlistBuddy, which this hand-laid bundle and the Linux build host do not have.
# packaging/macos/Info.plist.in carries both descriptions.
if(APPLE)
    target_link_libraries(driscord_client PRIVATE
        "-framework CoreServices"
        "-framework IOKit"
        "-framework Metal"
        "-framework IOSurface"
        "-framework Foundation"
        "-framework CoreVideo")
    qt_import_plugins(driscord_client INCLUDE
        Qt6::QDarwinCameraPermissionPlugin Qt6::QDarwinMicrophonePermissionPlugin)
    set_target_properties(driscord_client PROPERTIES
        _qt_has_QDarwinCameraPermissionPlugin_usage_description TRUE
        _qt_has_QDarwinMicrophonePermissionPlugin_usage_description TRUE)
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID)
    # SleepBlocker inhibits suspend/idle through the desktop portal;
    # DesktopNotifications sends native notifications on Wayland via org.freedesktop.Notifications.
    target_link_libraries(driscord_client PRIVATE Qt6::DBus)
    # driscord_client links driscord::google_webrtc which enforces -fuse-ld=lld.
    target_link_options(driscord_client PRIVATE "$<$<CONFIG:Release>:-Wl,--icf=safe>")
    set_target_properties(driscord_client PROPERTIES
        BUILD_RPATH "$ORIGIN;$<TARGET_FILE_DIR:Qt6::Core>"
        INSTALL_RPATH "$ORIGIN;$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    set_property(TARGET driscord_client APPEND PROPERTY BUILD_RPATH "$ORIGIN/cef")
    set_property(TARGET driscord_client APPEND PROPERTY INSTALL_RPATH "$ORIGIN/cef")
endif()

# Optimize qmlcachegen AOT-compiled UI sources for size without affecting
# media/audio/video C++ hot paths.
function(_driscord_optimize_qmlcache_for_size target)
    get_target_property(_sources ${target} SOURCES)
    if(NOT _sources)
        return()
    endif()
    if(MSVC)
        set(_size_flag "$<$<CONFIG:Release>:/O1>")
    else()
        set(_size_flag "$<$<CONFIG:Release>:-Os>")
    endif()
    foreach(_src IN LISTS _sources)
        if(_src MATCHES "qmlcache/.*\\.cpp$")
            set_source_files_properties("${_src}" PROPERTIES
                COMPILE_OPTIONS "${_size_flag}")
        endif()
    endforeach()
endfunction()
cmake_language(DEFER CALL _driscord_optimize_qmlcache_for_size driscord_client)

include("${CMAKE_SOURCE_DIR}/cmake/packaging/CameraEffectsDeploy.cmake")

if(UNIX AND NOT APPLE AND NOT ANDROID AND DRISCORD_ENABLE_PACKAGING)
    add_executable(driscord_launcher packaging/launcher.c)
    set_target_properties(driscord_launcher PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        LINKER_LANGUAGE C
        OUTPUT_NAME driscord
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/launcher"
        SKIP_BUILD_RPATH TRUE
        INSTALL_RPATH "")
    target_compile_options(driscord_launcher PRIVATE -Wall -Wextra -Wpedantic)

    install(TARGETS driscord_client
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        COMPONENT Runtime)

    if(TARGET driscord_codec_probe)
        install(TARGETS driscord_codec_probe
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            COMPONENT Runtime)
    endif()

    install(TARGETS driscord_launcher
        RUNTIME
        DESTINATION .
        COMPONENT Runtime)

    install(PROGRAMS $<TARGET_FILE:driscord_launcher>
        DESTINATION . RENAME AppRun COMPONENT Runtime)
    install(FILES packaging/appimage/driscord.desktop
        DESTINATION . COMPONENT Runtime)
    install(FILES packaging/appimage/driscord.svg
        DESTINATION . COMPONENT Runtime)
    install(FILES packaging/appimage/driscord.svg
        DESTINATION . RENAME .DirIcon COMPONENT Runtime)

    install(FILES packaging/README.txt
        DESTINATION .
        COMPONENT Runtime)


    foreach(_driscord_headless_plugin IN ITEMS
            Qt6::QOffscreenIntegrationPlugin
            Qt6::QMinimalIntegrationPlugin)
        if(NOT TARGET ${_driscord_headless_plugin})
            message(FATAL_ERROR
                "Required Qt platform plugin target is unavailable: "
                "${_driscord_headless_plugin}")
        endif()
        install(IMPORTED_RUNTIME_ARTIFACTS ${_driscord_headless_plugin}
            LIBRARY DESTINATION plugins/platforms
            COMPONENT Runtime)
    endforeach()
    unset(_driscord_headless_plugin)

    # Wayland is not a default Qt GUI plugin in the binary kit. Explicitly
    # include its platform, EGL and xdg-shell plugins in the deployment scan.
    foreach(_driscord_wayland_plugin IN ITEMS
            Qt6::QWaylandIntegrationPlugin
            Qt6::QWaylandEglClientBufferPlugin
            Qt6::QWaylandXdgShellIntegrationPlugin)
        if(NOT TARGET ${_driscord_wayland_plugin})
            message(FATAL_ERROR
                "Required Wayland plugin target is unavailable: "
                "${_driscord_wayland_plugin}")
        endif()
    endforeach()
    unset(_driscord_wayland_plugin)

    # Qt excludes libraries in system link directories by default. XCB/XKB
    # helpers are not present on every desktop, so ship the plugin's helpers.
    # POST_EXCLUDE_REGEXES would replace Qt's default system exclusions.
    # Qt writes these arguments unquoted into its deployment script.
    set(_driscord_cef_deploy_libraries
        "/libatk-1[.]0[.]so" "/libatk-bridge-2[.]0[.]so"
        "/libatspi[.]so" "/libcups[.]so"
        "/libgnutls[.]so" "/libnettle[.]so" "/libhogweed[.]so" "/libleancrypto[.]so"
        "/libgmp[.]so" "/libp11-kit[.]so" "/libidn2[.]so"
        "/libunistring[.]so" "/libtasn1[.]so"
        "/libXi[.]so" "/libXrender[.]so" "/libcairo[.]so"
        "/libdatrie[.]so" "/libfribidi[.]so" "/libgraphite2[.]so"
        "/libharfbuzz[.]so" "/libpango-1[.]0[.]so"
        "/libpixman-1[.]so" "/libpng16[.]so" "/libthai[.]so")
    string(JOIN " " _driscord_cef_deploy_libraries ${_driscord_cef_deploy_libraries})
    set(_driscord_cef_deploy_helper "")
    if(TARGET driscord_cef_helper)
        set(_driscord_cef_deploy_helper
            "ADDITIONAL_EXECUTABLES \"$<TARGET_FILE:driscord_cef_helper>\"")
    endif()
    qt6_generate_deploy_script(
        TARGET driscord_client
        OUTPUT_SCRIPT driscord_deploy_script
        CONTENT "
qt6_deploy_qml_imports(TARGET driscord_client PLUGINS_FOUND plugins_found)
qt6_deploy_runtime_dependencies(
    EXECUTABLE \"$<TARGET_FILE:driscord_client>\"
    ADDITIONAL_MODULES \${plugins_found}
    ${_driscord_cef_deploy_helper}
    GENERATE_QT_CONF NO_TRANSLATIONS
    INCLUDE_PLUGINS libqwayland libqt-plugin-wayland-egl libxdg-shell
    # Mesa, Vulkan and VA-API drivers come from the host and must match the host ABI.
    PRE_EXCLUDE_REGEXES
        \"^libwayland-client[.]so\" \"^libwayland-cursor[.]so\" \"^libwayland-egl[.]so\"
        \"^libva(?:-(?:drm|x11|wayland|glx))?[.]so\" \"^libvulkan[.]so\"
    POST_INCLUDE_REGEXES
        \"/libzstd[.]so\" \"/libxcb-cursor[.]so\" \"/libxcb-util[.]so\"
        \"/libxcb-icccm[.]so\" \"/libxcb-image[.]so\"
        \"/libxcb-keysyms[.]so\" \"/libxcb-randr[.]so\"
        \"/libxcb-render[.]so\" \"/libxcb-render-util[.]so\"
        \"/libxcb-shape[.]so\" \"/libxcb-shm[.]so\"
        \"/libxcb-sync[.]so\" \"/libxcb-xfixes[.]so\"
        \"/libxcb-xinerama[.]so\" \"/libxcb-xkb[.]so\"
        \"/libxkbcommon[.]so\" \"/libxkbcommon-x11[.]so\"
        \"/libSM[.]so\" \"/libICE[.]so\"
        \"/libuuid[.]so\" \"/libbsd[.]so\" \"/libmd[.]so\"
        \"/libbrotlidec[.]so\" \"/libbrotlicommon[.]so\"
        \"/libffi[.]so\" \"/libxkbfile[.]so\"
        ${_driscord_cef_deploy_libraries}
)")
    unset(_driscord_cef_deploy_helper)
    unset(_driscord_cef_deploy_libraries)
    install(SCRIPT ${driscord_deploy_script}
        COMPONENT Runtime)
    include("${CMAKE_SOURCE_DIR}/cmake/deps/LinuxSystemLibraries.cmake")
    # VA-API (libva*) must come from the host to match host GPU driver ABI;
    # Qt's libQt6FFmpegStub-va* and ffmpeg_frames.cpp dlopen it optionally so
    # hosts without libva still launch with software video.
    foreach(_driscord_runtime_soname IN LISTS DRISCORD_CEF_BUNDLED_SONAMES)
        unset(_driscord_runtime_library)
        unset(_driscord_runtime_library CACHE)
        find_file(_driscord_runtime_library "${_driscord_runtime_soname}"
            PATHS /lib /usr/lib
            PATH_SUFFIXES "${CMAKE_LIBRARY_ARCHITECTURE}" x86_64-linux-gnu
            NO_DEFAULT_PATH REQUIRED)
        get_filename_component(_driscord_runtime_real_file
            "${_driscord_runtime_library}" REALPATH)
        install(FILES "${_driscord_runtime_real_file}"
            DESTINATION lib RENAME "${_driscord_runtime_soname}"
            COMPONENT Runtime)
    endforeach()
    # Replace build-host CUPS/Cairo with the pinned builds for our glibc floor.
    # Host-executor CI jobs do not inherit Docker ENV values, so fall back to /opt/cef-runtime.
    if(DEFINED ENV{DRISCORD_CEF_COMPAT_ROOT})
        set(_driscord_cef_compat_root "$ENV{DRISCORD_CEF_COMPAT_ROOT}")
    elseif(IS_DIRECTORY "/opt/cef-runtime")
        set(_driscord_cef_compat_root "/opt/cef-runtime")
    else()
        set(_driscord_cef_compat_root "")
    endif()
    if(NOT _driscord_cef_compat_root STREQUAL "")
        install(DIRECTORY "${_driscord_cef_compat_root}/usr/lib/x86_64-linux-gnu/"
            DESTINATION lib COMPONENT Runtime)
        install(DIRECTORY "${_driscord_cef_compat_root}/usr/share/doc/"
            DESTINATION licenses/cef COMPONENT Runtime)
    endif()
    unset(_driscord_cef_compat_root)

    install(CODE "include(\"${CMAKE_SOURCE_DIR}/cmake/packaging/QtPrune.cmake\")
        driscord_qt_prune(LINUX \"\${CMAKE_INSTALL_PREFIX}\")" COMPONENT Runtime)
endif()

if(WIN32 AND DRISCORD_ENABLE_PACKAGING)
    find_package(Qt6 REQUIRED COMPONENTS Svg)

    if("$ENV{DRISCORD_MSVC_REDIST_DIR}" STREQUAL "")
        message(FATAL_ERROR
            "Windows packaging needs DRISCORD_MSVC_REDIST_DIR: a directory "
            "with the Microsoft.VC143.CRT redistributable DLLs "
            "(msvcp140*.dll, vcruntime140*.dll) for the /MD Qt libraries.")
    endif()
    file(TO_CMAKE_PATH "$ENV{DRISCORD_MSVC_REDIST_DIR}" _driscord_redist_dir)
    if(NOT EXISTS "${_driscord_redist_dir}/msvcp140.dll")
        message(FATAL_ERROR
            "DRISCORD_MSVC_REDIST_DIR=${_driscord_redist_dir} does not "
            "contain msvcp140.dll")
    endif()

    foreach(_driscord_qt_var QT6_INSTALL_PREFIX QT6_INSTALL_QML QT6_INSTALL_BINS)
        if("${${_driscord_qt_var}}" STREQUAL "")
            message(FATAL_ERROR "${_driscord_qt_var} is not provided by Qt6")
        endif()
    endforeach()
    set(_driscord_qt_qml_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}")
    set(_driscord_qt_bin_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}")

    install(TARGETS driscord_client
        RUNTIME DESTINATION .
        COMPONENT Runtime)

    if(TARGET driscord_codec_probe)
        install(TARGETS driscord_codec_probe
            RUNTIME DESTINATION .
            COMPONENT Runtime)
    endif()

    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/packaging/qt.conf"
        CONTENT "[Paths]\nPrefix = .\nPlugins = plugins\nQmlImports = qml\nLibraryExecutables = .\nData = .\nTranslations = translations\n"
        NEWLINE_STYLE UNIX)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/packaging/qt.conf"
        DESTINATION . COMPONENT Runtime)

    set(_driscord_win_plugins
        Qt6::QWindowsIntegrationPlugin
        Qt6::QModernWindowsStylePlugin
        Qt6::QSvgIconPlugin
        Qt6::QSvgPlugin
        Qt6::QJpegPlugin
        Qt6::QICOPlugin
        Qt6::QGifPlugin
        Qt6::QSchannelBackendPlugin
        Qt6::QFFmpegMediaPlugin
        Qt6::QWindowsMediaPlugin)
    foreach(_driscord_win_plugin IN LISTS _driscord_win_plugins)
        if(NOT TARGET ${_driscord_win_plugin})
            message(FATAL_ERROR
                "Required Qt plugin target is unavailable: "
                "${_driscord_win_plugin}")
        endif()
        get_target_property(_driscord_win_plugin_type
            ${_driscord_win_plugin} QT_PLUGIN_TYPE)
        if(NOT _driscord_win_plugin_type)
            message(FATAL_ERROR
                "${_driscord_win_plugin} does not declare QT_PLUGIN_TYPE")
        endif()
        install(IMPORTED_RUNTIME_ARTIFACTS ${_driscord_win_plugin}
            RUNTIME DESTINATION "plugins/${_driscord_win_plugin_type}"
            LIBRARY DESTINATION "plugins/${_driscord_win_plugin_type}"
            COMPONENT Runtime)
    endforeach()
    unset(_driscord_win_plugin)
    unset(_driscord_win_plugin_type)

    set(_driscord_win_qml_modules
        Qt/labs/folderlistmodel
        QtMultimedia
        QtQml
        QtQml/Base
        QtQml/Models
        QtQml/WorkerScript
        QtQuick
        QtQuick/Controls
        QtQuick/Controls/Basic
        QtQuick/Controls/Basic/impl
        QtQuick/Controls/Windows
        QtQuick/Controls/impl
        QtQuick/Dialogs
        QtQuick/Dialogs/quickimpl
        QtQuick/Effects
        QtQuick/Layouts
        QtQuick/NativeStyle
        QtQuick/Shapes
        QtQuick/Templates
        QtQuick/Window)
    foreach(_driscord_win_qml_module IN LISTS _driscord_win_qml_modules)
        if(_driscord_win_qml_module STREQUAL "QtQml/Base"
                AND NOT EXISTS "${_driscord_qt_qml_dir}/${_driscord_win_qml_module}/qmldir")
            continue()
        endif()
        if(NOT EXISTS "${_driscord_qt_qml_dir}/${_driscord_win_qml_module}/qmldir")
            message(FATAL_ERROR
                "QML module is missing from the Windows Qt kit: "
                "${_driscord_win_qml_module}")
        endif()
        install(DIRECTORY "${_driscord_qt_qml_dir}/${_driscord_win_qml_module}/"
            DESTINATION "qml/${_driscord_win_qml_module}"
            COMPONENT Runtime
            PATTERN "*.pdb" EXCLUDE
            PATTERN "*d.dll" EXCLUDE)
    endforeach()
    unset(_driscord_win_qml_module)

    # QtQuick/Controls is copied whole, so the styles the client never loads
    # come along with it. They have to go before the import walk below: it
    # globs qml/*.dll and would otherwise pull each style's implementation
    # DLL into the package as a dependency. cmake/packaging/QtPrune.cmake holds
    # the list the VerifyPackage*.cmake gates also check.
    install(CODE "include(\"${CMAKE_SOURCE_DIR}/cmake/packaging/QtPrune.cmake\")
        driscord_qt_prune(WINDOWS \"\${CMAKE_INSTALL_PREFIX}\")" COMPONENT Runtime)

    install(CODE "set(DRISCORD_QT_BIN_DIR \"${_driscord_qt_bin_dir}\")"
        COMPONENT Runtime)
    install(CODE "set(DRISCORD_MSVC_REDIST_DIR \"${_driscord_redist_dir}\")"
        COMPONENT Runtime)
    install(CODE "set(CMAKE_OBJDUMP \"${CMAKE_OBJDUMP}\")" COMPONENT Runtime)
    install(CODE
        "include(\"${CMAKE_SOURCE_DIR}/cmake/deps/WindowsSystemDlls.cmake\")"
        COMPONENT Runtime)
    install(CODE [[
        # Install scripts run under CMake's minimum policy floor, where
        # IN_LIST (CMP0057) is not an if() operator yet.
        cmake_policy(VERSION 3.25)
        function(_driscord_pe_imports _driscord_binary _driscord_out)
            execute_process(
                COMMAND "${CMAKE_OBJDUMP}" -p "${_driscord_binary}"
                RESULT_VARIABLE _driscord_objdump_result
                OUTPUT_VARIABLE _driscord_objdump_output
                ERROR_VARIABLE _driscord_objdump_error)
            if(NOT _driscord_objdump_result EQUAL 0)
                message(FATAL_ERROR
                    "objdump failed for ${_driscord_binary}: "
                    "${_driscord_objdump_error}")
            endif()
            string(REGEX MATCHALL "DLL Name: [^\n]+" _driscord_imports
                "${_driscord_objdump_output}")
            list(TRANSFORM _driscord_imports
                REPLACE "^DLL Name: *" "")
            list(TRANSFORM _driscord_imports STRIP)
            list(TRANSFORM _driscord_imports TOLOWER)
            set(${_driscord_out} "${_driscord_imports}" PARENT_SCOPE)
        endfunction()

        # PE import references are case-insensitive; index the search
        # directories by lowercased file name once.
        foreach(_driscord_search_dir IN ITEMS
                "${DRISCORD_QT_BIN_DIR}" "${DRISCORD_MSVC_REDIST_DIR}")
            file(GLOB _driscord_search_files LIST_DIRECTORIES FALSE
                "${_driscord_search_dir}/*.dll")
            foreach(_driscord_search_file IN LISTS _driscord_search_files)
                get_filename_component(_driscord_search_name
                    "${_driscord_search_file}" NAME)
                string(TOLOWER "${_driscord_search_name}" _driscord_search_name)
                if(NOT DEFINED "_driscord_provider_${_driscord_search_name}")
                    set(_driscord_provider_${_driscord_search_name}
                        "${_driscord_search_file}")
                endif()
            endforeach()
        endforeach()

        file(GLOB_RECURSE _driscord_pending LIST_DIRECTORIES FALSE
            "${CMAKE_INSTALL_PREFIX}/plugins/*.dll"
            "${CMAKE_INSTALL_PREFIX}/qml/*.dll")
        list(APPEND _driscord_pending
            "${CMAKE_INSTALL_PREFIX}/driscord_client.exe")
        if(EXISTS "${CMAKE_INSTALL_PREFIX}/driscord_codec_probe.exe")
            list(APPEND _driscord_pending
                "${CMAKE_INSTALL_PREFIX}/driscord_codec_probe.exe")
        endif()
        set(_driscord_shipped "")
        file(GLOB _driscord_root_binaries LIST_DIRECTORIES FALSE
            "${CMAKE_INSTALL_PREFIX}/*.dll")
        # Recheck dependencies of DLLs left by an interrupted install too.
        list(APPEND _driscord_pending ${_driscord_root_binaries})
        list(REMOVE_DUPLICATES _driscord_pending)
        foreach(_driscord_binary IN LISTS _driscord_pending)
            get_filename_component(_driscord_name "${_driscord_binary}" NAME)
            string(TOLOWER "${_driscord_name}" _driscord_name)
            list(APPEND _driscord_shipped "${_driscord_name}")
        endforeach()

        while(_driscord_pending)
            list(POP_FRONT _driscord_pending _driscord_binary)
            _driscord_pe_imports("${_driscord_binary}" _driscord_imports)
            foreach(_driscord_import IN LISTS _driscord_imports)
                if(_driscord_import IN_LIST _driscord_shipped
                        OR _driscord_import MATCHES
                            "${DRISCORD_WINDOWS_SYSTEM_DLL_REGEX}")
                    continue()
                endif()
                if(NOT DEFINED "_driscord_provider_${_driscord_import}")
                    message(FATAL_ERROR
                        "${_driscord_binary} imports ${_driscord_import}, "
                        "which is neither packaged, in the Qt kit, in the CRT "
                        "redist, nor an operating-system DLL")
                endif()
                file(INSTALL "${_driscord_provider_${_driscord_import}}"
                    DESTINATION "${CMAKE_INSTALL_PREFIX}")
                list(APPEND _driscord_shipped "${_driscord_import}")
                get_filename_component(_driscord_provider_name
                    "${_driscord_provider_${_driscord_import}}" NAME)
                list(APPEND _driscord_pending
                    "${CMAKE_INSTALL_PREFIX}/${_driscord_provider_name}")
            endforeach()
        endwhile()
    ]] COMPONENT Runtime)
    unset(_driscord_win_qml_modules)
    unset(_driscord_win_plugins)
    unset(_driscord_qt_qml_dir)
    unset(_driscord_qt_bin_dir)
    unset(_driscord_redist_dir)
endif()

if(APPLE AND DRISCORD_ENABLE_PACKAGING)
    find_package(Qt6 REQUIRED COMPONENTS Svg)

    foreach(_driscord_qt_var QT6_INSTALL_PREFIX QT6_INSTALL_QML QT6_INSTALL_LIBS)
        if("${${_driscord_qt_var}}" STREQUAL "")
            message(FATAL_ERROR "${_driscord_qt_var} is not provided by Qt6")
        endif()
    endforeach()
    foreach(_driscord_tool DRISCORD_OTOOL DRISCORD_LIPO)
        if(NOT ${_driscord_tool})
            message(FATAL_ERROR
                "macOS packaging needs ${_driscord_tool} "
                "(see cmake/toolchain/macos-clang.cmake)")
        endif()
    endforeach()
    set(_driscord_qt_qml_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}")
    set(_driscord_qt_lib_dir "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
    set(_driscord_app "${DRISCORD_CLIENT_MAC_BUNDLE}/Contents")

    # The bundle is laid out by hand, like the Windows tree, because
    # macdeployqt is a Mach-O tool that cannot run on the build host. The run
    # path is linked in rather than rewritten at install time: install_name_tool
    # would invalidate the linker's ad-hoc signature, without which arm64 macOS
    # refuses to start the binary.
    set_target_properties(driscord_client PROPERTIES
        MACOSX_BUNDLE FALSE
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "@executable_path/../Frameworks")

    install(TARGETS driscord_client
        RUNTIME DESTINATION "${_driscord_app}/MacOS"
        COMPONENT Runtime)

    if(TARGET driscord_codec_probe)
        set_target_properties(driscord_codec_probe PROPERTIES
            MACOSX_BUNDLE FALSE
            BUILD_WITH_INSTALL_RPATH TRUE
            INSTALL_RPATH "@executable_path/../Frameworks")
        install(TARGETS driscord_codec_probe
            RUNTIME DESTINATION "${_driscord_app}/MacOS"
            COMPONENT Runtime)
    endif()

    configure_file(packaging/macos/Info.plist.in
        "${CMAKE_CURRENT_BINARY_DIR}/packaging/Info.plist" @ONLY)
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/packaging/PkgInfo"
        CONTENT "APPL????" NEWLINE_STYLE UNIX)
    install(FILES
            "${CMAKE_CURRENT_BINARY_DIR}/packaging/Info.plist"
            "${CMAKE_CURRENT_BINARY_DIR}/packaging/PkgInfo"
        DESTINATION "${_driscord_app}" COMPONENT Runtime)
    install(FILES packaging/macos/driscord.icns
        DESTINATION "${_driscord_app}/Resources" COMPONENT Runtime)

    # Inside a bundle Qt resolves qt.conf from Contents/Resources and takes
    # Contents as the prefix.
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/packaging/qt.conf"
        CONTENT "[Paths]\nPlugins = PlugIns\nQmlImports = Resources/qml\n"
        NEWLINE_STYLE UNIX)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/packaging/qt.conf"
        DESTINATION "${_driscord_app}/Resources" COMPONENT Runtime)

    set(_driscord_mac_plugins
        Qt6::QCocoaIntegrationPlugin
        Qt6::QMacStylePlugin
        Qt6::QSvgIconPlugin
        Qt6::QSvgPlugin
        Qt6::QJpegPlugin
        Qt6::QICOPlugin
        Qt6::QGifPlugin
        Qt6::QSecureTransportBackendPlugin
        Qt6::QFFmpegMediaPlugin
        Qt6::QDarwinMediaPlugin)
    foreach(_driscord_mac_plugin IN LISTS _driscord_mac_plugins)
        if(NOT TARGET ${_driscord_mac_plugin})
            message(FATAL_ERROR
                "Required Qt plugin target is unavailable: "
                "${_driscord_mac_plugin}")
        endif()
        get_target_property(_driscord_mac_plugin_type
            ${_driscord_mac_plugin} QT_PLUGIN_TYPE)
        if(NOT _driscord_mac_plugin_type)
            message(FATAL_ERROR
                "${_driscord_mac_plugin} does not declare QT_PLUGIN_TYPE")
        endif()
        install(IMPORTED_RUNTIME_ARTIFACTS ${_driscord_mac_plugin}
            LIBRARY DESTINATION
                "${_driscord_app}/PlugIns/${_driscord_mac_plugin_type}"
            COMPONENT Runtime)
    endforeach()
    unset(_driscord_mac_plugin)
    unset(_driscord_mac_plugin_type)

    set(_driscord_mac_qml_modules
        Qt/labs/folderlistmodel
        QtMultimedia
        QtQml
        QtQml/Base
        QtQml/Models
        QtQml/WorkerScript
        QtQuick
        QtQuick/Controls
        QtQuick/Controls/Basic
        QtQuick/Controls/Basic/impl
        QtQuick/Controls/impl
        QtQuick/Dialogs
        QtQuick/Dialogs/quickimpl
        QtQuick/Effects
        QtQuick/Layouts
        QtQuick/Shapes
        QtQuick/Templates
        QtQuick/Window)
    foreach(_driscord_mac_qml_module IN LISTS _driscord_mac_qml_modules)
        if(_driscord_mac_qml_module STREQUAL "QtQml/Base"
                AND NOT EXISTS "${_driscord_qt_qml_dir}/${_driscord_mac_qml_module}/qmldir")
            continue()
        endif()
        if(NOT EXISTS "${_driscord_qt_qml_dir}/${_driscord_mac_qml_module}/qmldir")
            message(FATAL_ERROR
                "QML module is missing from the macOS Qt kit: "
                "${_driscord_mac_qml_module}")
        endif()
        install(DIRECTORY "${_driscord_qt_qml_dir}/${_driscord_mac_qml_module}/"
            DESTINATION "${_driscord_app}/Resources/qml/${_driscord_mac_qml_module}"
            COMPONENT Runtime
            PATTERN "*.dSYM" EXCLUDE)
    endforeach()
    unset(_driscord_mac_qml_module)

    # Same reason as on Windows: QtQuick/Controls arrives whole, and the
    # styles nothing loads must go before the dependency walk sees their
    # plugins. cmake/packaging/VerifyPackageMacos.cmake fails the package if they stay.
    install(CODE "include(\"${CMAKE_SOURCE_DIR}/cmake/packaging/QtPrune.cmake\")
        driscord_qt_prune(MACOS \"\${CMAKE_INSTALL_PREFIX}/${DRISCORD_CLIENT_MAC_BUNDLE}/Contents\")" COMPONENT Runtime)

    install(CODE "set(DRISCORD_QT_LIB_DIR \"${_driscord_qt_lib_dir}\")
set(DRISCORD_OTOOL \"${DRISCORD_OTOOL}\")
set(DRISCORD_LIPO \"${DRISCORD_LIPO}\")
set(DRISCORD_BUNDLE \"\${CMAKE_INSTALL_PREFIX}/${DRISCORD_CLIENT_MAC_BUNDLE}\")"
        COMPONENT Runtime)
    install(SCRIPT "${CMAKE_SOURCE_DIR}/cmake/packaging/DeployMacBundle.cmake"
        COMPONENT Runtime)
    unset(_driscord_mac_qml_modules)
    unset(_driscord_mac_plugins)
    unset(_driscord_app)
    unset(_driscord_qt_qml_dir)
    unset(_driscord_qt_lib_dir)
endif()

if(NOT ANDROID)
    if(TARGET driscord_codec_probe)
        add_dependencies(driscord_client driscord_codec_probe)
    endif()
    include("${CMAKE_SOURCE_DIR}/cmake/deps/ProxyEngine.cmake")
    driscord_stage_proxy_engine(driscord_client)
endif()

if(BUILD_TESTS)
    add_subdirectory(tests/app)
endif()

if(ANDROID)
    qt_import_plugins(driscord_client EXCLUDE_BY_TYPE qmltooling)
    # shortcut: Qt 6.11 scans client/tests despite QT_QML_ROOT_PATH; revisit on the next Qt bump.
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL
        set_property TARGET driscord_client PROPERTY
        _qt_android_native_qml_root_paths "$<TARGET_PROPERTY:driscord_client,SOURCE_DIR>/qml")
endif()
