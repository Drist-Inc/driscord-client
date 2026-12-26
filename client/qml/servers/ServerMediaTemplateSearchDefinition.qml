pragma ComponentBehavior: Bound
import QtQuick
import driscord as App

App.SettingsSearchSection {
    id: definition

    required property App.Directory directory
    sectionId: "mediaTemplate"
    translationContext: "ServerSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Media")
    readonly property bool available: Object.keys(definition.directory.selectedServerMediaTemplate).length > 0
    readonly property bool editable: definition.directory.canEditSelectedServerMediaTemplate && !definition.directory.serverMediaTemplateSaving
    readonly property string disabledReason: definition.directory.serverMediaTemplateSaving
        ? qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "Wait for the current media settings operation to finish."))
        : ""
    readonly property alias voiceBitrate: voiceBitrateEntry
    readonly property alias streamAudioBitrate: streamAudioBitrateEntry
    readonly property alias streamMaxBitrate: streamMaxBitrateEntry
    readonly property alias streamMaxHeight: streamMaxHeightEntry
    readonly property alias streamMaxFps: streamMaxFpsEntry

    component MediaEntry: App.SettingsSearchEntry {
        translationContext: "ServerSettingsDialog"
        included: definition.available
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.disabledReason
    }

    MediaEntry {
        id: voiceBitrateEntry
        key: "server.media-template.voice-bitrate"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Voice bitrate")
    }
    MediaEntry {
        id: streamAudioBitrateEntry
        key: "server.media-template.stream-audio-bitrate"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Screen share sound bitrate")
    }
    MediaEntry {
        id: streamMaxBitrateEntry
        key: "server.media-template.stream-max-bitrate"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Stream bitrate ceiling")
    }
    MediaEntry {
        id: streamMaxHeightEntry
        key: "server.media-template.stream-max-height"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Maximum stream resolution")
    }
    MediaEntry {
        id: streamMaxFpsEntry
        key: "server.media-template.stream-max-fps"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Maximum stream FPS")
    }
}
