find_package(Qt6 6.11 REQUIRED COMPONENTS Quick QuickControls2 Test)
qt_standard_project_setup(REQUIRES 6.5)
qt_policy(SET QTP0004 NEW)
get_filename_component(driscord_source "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
qt_add_executable(driscord_spaces_preview
    "${driscord_source}/client/app/spaces/preview_main.cpp"
    "${driscord_source}/client/app/data/RecordModel.cpp"
    "${driscord_source}/client/app/data/RecordModel.h"
    "${driscord_source}/client/app/calls/VoiceMode.h"
    "${driscord_source}/client/app/spaces/SpacesDocuments.cpp"
    "${driscord_source}/client/app/spaces/SpacesDocuments.h"
    "${driscord_source}/client/app/spaces/SpaceAvatars.cpp"
    "${driscord_source}/client/app/spaces/SpaceAvatars.h"
    "${driscord_source}/client/app/spaces/SpaceCanvas.cpp"
    "${driscord_source}/client/app/spaces/SpaceDepthScene.cpp"
    "${driscord_source}/client/app/spaces/SpaceCanvas.h"
    "${driscord_source}/client/app/spaces/SpaceEditSession.cpp"
    "${driscord_source}/client/app/spaces/SpaceEditSession.h"
    "${driscord_source}/client/app/spaces/SpacesScene.cpp"
    "${driscord_source}/client/app/spaces/SpacesWalls.cpp"
    "${driscord_source}/client/app/spaces/SpacesScene.h")
target_include_directories(driscord_spaces_preview PRIVATE
    "${driscord_source}/client/app" "${driscord_source}/client/app/spaces"
    "${driscord_source}/client/app/calls")
target_link_libraries(driscord_spaces_preview PRIVATE driscord_spaces Qt6::Quick Qt6::QuickControls2 Qt6::Test)
if(PROJECT_NAME STREQUAL "driscord_spaces_foundation")
    enable_language(C)
    include("${driscord_source}/cmake/deps/WasmImageDecoder.cmake")
    target_sources(driscord_spaces_preview PRIVATE "${driscord_source}/client/core/media/sandboxed_image_decoder.cpp")
    target_include_directories(driscord_spaces_preview PRIVATE "${driscord_source}/client/core")
    target_link_libraries(driscord_spaces_preview PRIVATE
        wasm_image_decoder::wasm_image_decoder wasm_image_decoder::rt)
else()
    target_link_libraries(driscord_spaces_preview PRIVATE driscord_sandboxed_image_decoder)
endif()
set(spaces_qml
    qml/Theme.qml qml/Platform.qml qml/ui/DiscordDialog.qml qml/ui/Divider.qml qml/ui/DiscordButton.qml qml/ui/DiscordComboBox.qml
    qml/ui/SurfaceEnterTransition.qml qml/ui/SurfaceExitTransition.qml qml/ui/DiscordPopup.qml
    qml/ui/ColorPicker.qml qml/ui/ColorSelectionPanel.qml
    qml/ui/DiscordScrollBar.qml qml/ui/DiscordSlider.qml qml/ui/DiscordCheckBox.qml qml/ui/DiscordTextField.qml qml/ui/IconBox.qml
    qml/ui/IconButton.qml qml/spaces/SpaceCameraControls.qml qml/spaces/SpaceDepthMask.qml
    qml/spaces/SpaceFloorControls.qml qml/spaces/SpaceEffectsPalette.qml qml/spaces/SpaceRoomPanel.qml qml/spaces/SpaceRoomColorPicker.qml qml/spaces/SpaceBlockPalette.qml qml/spaces/SpaceObjectPalette.qml qml/spaces/SpaceObjectSlots.qml qml/spaces/SpaceObjectCard.qml qml/spaces/SpaceObjectInspector.qml qml/spaces/SpaceAvatar.qml qml/spaces/SpaceView.qml qml/spaces/SpacesWindow.qml)
list(TRANSFORM spaces_qml PREPEND "${driscord_source}/client/")
# The offline tool has no Session/media services. Preserve the shared renderer
# and its keyed models, while replacing only the nullable network-facing types
# and the monitor playback component in this target's QML module.
foreach(component SpaceView SpaceAvatar)
    set(original "${driscord_source}/client/qml/spaces/${component}.qml")
    set(preview "${CMAKE_CURRENT_BINARY_DIR}/${component}.qml")
    file(READ "${original}" preview_source)
    foreach(preview_type Session VideoSinks Media AvatarTint)
        string(REPLACE "property App.${preview_type}" "property var" preview_source "${preview_source}")
    endforeach()
    file(CONFIGURE OUTPUT "${preview}" CONTENT "${preview_source}" @ONLY)
    list(REMOVE_ITEM spaces_qml "${original}")
    list(APPEND preview_files "${preview}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    set_source_files_properties("${preview}" PROPERTIES QT_RESOURCE_ALIAS "qml/spaces/${component}.qml")
endforeach()
list(APPEND spaces_qml "${CMAKE_CURRENT_SOURCE_DIR}/SpaceMonitor.qml")

foreach(spaces_qml_file IN LISTS spaces_qml)
    if(spaces_qml_file STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/SpaceMonitor.qml")
        set(spaces_alias "qml/spaces/SpaceMonitor.qml")
    else()
        file(RELATIVE_PATH spaces_alias "${driscord_source}/client" "${spaces_qml_file}")
    endif()
    set_source_files_properties("${spaces_qml_file}" PROPERTIES QT_RESOURCE_ALIAS "${spaces_alias}")
endforeach()
list(APPEND spaces_qml ${preview_files})
set_source_files_properties("${driscord_source}/client/qml/Theme.qml" "${driscord_source}/client/qml/Platform.qml" PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(driscord_spaces_preview URI driscord VERSION 1.0
    DEPENDENCIES QtQuick QtQml.Models QML_FILES ${spaces_qml})
file(GLOB spaces_assets CONFIGURE_DEPENDS "${driscord_source}/client/resources/spaces/*.png")
qt_add_resources(driscord_spaces_preview spaces_assets PREFIX "/spaces"
    BASE "${driscord_source}/client/resources/spaces" FILES ${spaces_assets})
qt_add_resources(driscord_spaces_preview spaces_icons PREFIX "/icons"
    BASE "${driscord_source}/client/resources/icons"
    FILES "${driscord_source}/client/resources/icons/chevron-down.svg"
          "${driscord_source}/client/resources/icons/x.svg"
          "${driscord_source}/client/resources/icons/trash.svg"
          "${driscord_source}/client/resources/icons/select-object.svg"
          "${driscord_source}/client/resources/icons/move-object.svg"
          "${driscord_source}/client/resources/icons/mirror-object.svg"
          "${driscord_source}/client/resources/icons/check.svg"
          "${driscord_source}/client/resources/icons/mic-off.svg"
          "${driscord_source}/client/resources/icons/headphones-off.svg"
          "${driscord_source}/client/resources/icons/monitor.svg"
          "${driscord_source}/client/resources/icons/erase.svg"
          "${driscord_source}/client/resources/icons/rotate-left.svg"
          "${driscord_source}/client/resources/icons/rotate-right.svg"
          "${driscord_source}/client/resources/icons/view-direction.svg")
add_test(NAME spaces_preview_smoke COMMAND driscord_spaces_preview --self-test)
set_tests_properties(spaces_preview_smoke PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    LABELS "spaces;client;ui" TIMEOUT 30)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/CheckSpaceColors.cmake" CONTENT
    "cmake_minimum_required(VERSION 3.25)\nset(QML_DIR \"${driscord_source}/client/qml\")\ninclude(\"${driscord_source}/client/tests/app/CheckQmlColors.cmake\")\n")
add_test(NAME spaces_theme_colors
    COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/CheckSpaceColors.cmake")
set_tests_properties(spaces_theme_colors PROPERTIES LABELS "spaces;client;ui")
