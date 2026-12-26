pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property bool visibleSettings
    required property bool editable
    required property string disabledReason
    required property bool voiceRegionVisible
    required property string voiceRegionStatus
    sectionId: "media"
    translationContext: "ChannelSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Media")
    readonly property alias voiceBitrate: voiceEntry
    readonly property alias streamAudioBitrate: audioEntry
    readonly property alias streamMaxBitrate: bitrateEntry
    readonly property alias streamMaxHeight: heightEntry
    readonly property alias streamMaxFps: fpsEntry
    readonly property alias voiceRegion: regionEntry
    component MediaEntry: App.SettingsSearchEntry {
        translationContext: "ChannelSettingsDialog"
        included: definition.visibleSettings
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.disabledReason
    }
    MediaEntry {
        id: voiceEntry
        key: "channel.media.voice-bitrate"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Voice bitrate")
    }
    MediaEntry {
        id: audioEntry
        key: "channel.media.stream-audio-bitrate"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Screen share sound bitrate")
    }
    MediaEntry {
        id: bitrateEntry
        key: "channel.media.stream-max-bitrate"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Stream bitrate ceiling")
    }
    MediaEntry {
        id: heightEntry
        key: "channel.media.stream-max-height"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Maximum stream resolution")
    }
    MediaEntry {
        id: fpsEntry
        key: "channel.media.stream-max-fps"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Maximum stream FPS")
    }
    MediaEntry {
        id: regionEntry
        key: "channel.media.voice-region"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Preferred room region")
        included: definition.visibleSettings && definition.voiceRegionVisible
        availability: definition.editable && definition.voiceRegionStatus === "" ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.editable ? definition.voiceRegionStatus : definition.disabledReason
    }
}
