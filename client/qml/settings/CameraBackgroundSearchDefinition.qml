pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Media media
    readonly property alias mode: modeEntry
    readonly property alias image: imageEntry
    sectionId: "video"
    translationContext: "CameraBackgroundControls"
    titleSource: QT_TRANSLATE_NOOP("CameraBackgroundControls", "Camera background")

    App.SettingsSearchEntry {
        id: modeEntry
        key: "user.video.camera-background-mode"
        translationContext: "CameraBackgroundControls"
        titleSource: QT_TRANSLATE_NOOP("CameraBackgroundControls", "Camera background")
        aliasesSource: QT_TRANSLATE_NOOP("CameraBackgroundControls", "camera background blur effect")
    }

    App.SettingsSearchEntry {
        id: imageEntry
        key: "user.video.camera-background-image"
        translationContext: "CameraBackgroundControls"
        titleSource: QT_TRANSLATE_NOOP("CameraBackgroundControls", "Choose image…")
        aliasesSource: QT_TRANSLATE_NOOP("CameraBackgroundControls", "camera background image picture")
        included: definition.media.cameraBackgroundMode === "image"
        availability: !Platform.isWeb || definition.media.cameraBackgroundSupported ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("CameraEffects", "Background effects are unavailable. Turn the effect off or try again.")
    }
}
