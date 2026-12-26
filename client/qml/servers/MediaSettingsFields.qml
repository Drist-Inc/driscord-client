pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    required property App.SettingsSearchEntry voiceBitrateEntry
    required property App.SettingsSearchEntry streamAudioBitrateEntry
    required property App.SettingsSearchEntry streamMaxBitrateEntry
    required property App.SettingsSearchEntry streamMaxHeightEntry
    required property App.SettingsSearchEntry streamMaxFpsEntry
    required property App.SettingsSearchSession searchSession
    required property Item searchViewport
    required property var mediaValues
    required property var savedMedia
    property string objectNamePrefix: "media"
    readonly property var audioBitrateOptions: [32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384]
    readonly property var streamMaxBitrateOptions: [0, 2000, 4000, 6000, 8000, 12000, 16000, 24000, 30000]
    readonly property var streamMaxHeightOptions: [0, 2160, 1440, 1080, 720, 480, 360]
    readonly property var streamMaxFpsOptions: [0, 240, 160, 144, 120, 60, 30, 15]

    signal valuePicked(string field, int value)

    spacing: Theme.space12

    function optionsWithSaved(options, saved, descending = false) {
        if (saved === undefined || options.indexOf(saved) >= 0)
            return options;
        return options.concat([saved]).sort((left, right) => {
            if (left === 0)
                return -1;
            if (right === 0)
                return 1;
            return descending ? right - left : left - right;
        });
    }

    MediaCombo {
        objectName: root.objectNamePrefix + "VoiceBitrate"
        entry: root.voiceBitrateEntry
        values: root.optionsWithSaved(root.audioBitrateOptions, root.savedMedia.voiceBitrate)
        labelOf: value => qsTranslate("ChannelSettingsDialog", "%1 kbit/s").arg(value)
        selected: root.mediaValues.voiceBitrate ?? 64
        field: "voiceBitrate"
    }
    MediaCombo {
        objectName: root.objectNamePrefix + "StreamAudioBitrate"
        entry: root.streamAudioBitrateEntry
        values: root.optionsWithSaved(root.audioBitrateOptions, root.savedMedia.streamAudioBitrate)
        labelOf: value => qsTranslate("ChannelSettingsDialog", "%1 kbit/s").arg(value)
        selected: root.mediaValues.streamAudioBitrate ?? 128
        field: "streamAudioBitrate"
    }
    MediaCombo {
        objectName: root.objectNamePrefix + "StreamMaxBitrate"
        entry: root.streamMaxBitrateEntry
        values: root.optionsWithSaved(root.streamMaxBitrateOptions, root.savedMedia.streamMaxBitrate)
        labelOf: value => value === 0 ? qsTranslate("ChannelSettingsDialog", "Auto") : qsTranslate("ChannelSettingsDialog", "%1 Mbit/s").arg(value / 1000)
        selected: root.mediaValues.streamMaxBitrate ?? 0
        field: "streamMaxBitrate"
    }
    MediaCombo {
        objectName: root.objectNamePrefix + "StreamMaxHeight"
        entry: root.streamMaxHeightEntry
        values: root.optionsWithSaved(root.streamMaxHeightOptions, root.savedMedia.streamMaxHeight, true)
        labelOf: value => value === 0 ? qsTranslate("ChannelSettingsDialog", "Any") : qsTranslate("ChannelSettingsDialog", "%1p").arg(value)
        selected: root.mediaValues.streamMaxHeight ?? 0
        field: "streamMaxHeight"
    }
    MediaCombo {
        objectName: root.objectNamePrefix + "StreamMaxFps"
        entry: root.streamMaxFpsEntry
        values: root.optionsWithSaved(root.streamMaxFpsOptions, root.savedMedia.streamMaxFps, true)
        labelOf: value => value === 0 ? qsTranslate("ChannelSettingsDialog", "Any") : qsTranslate("ChannelSettingsDialog", "%1 FPS").arg(value)
        selected: root.mediaValues.streamMaxFps ?? 0
        field: "streamMaxFps"
    }

    component MediaCombo: ColumnLayout {
        id: mediaCombo
        required property App.SettingsSearchEntry entry
        required property string field
        property var values: []
        property var labelOf: value => String(value)
        property int selected: 0
        signal picked(string field, int value)

        spacing: Theme.space4
        Layout.fillWidth: true
        Layout.minimumWidth: 0

        Text {
            textFormat: Text.PlainText
            text: qsTranslate(mediaCombo.entry.translationContext, mediaCombo.entry.titleSource)
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            wrapMode: Text.Wrap
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        DiscordComboBox {
            id: mediaBox
            objectName: mediaCombo.objectName + "Box"
            model: mediaCombo.values.map(value => mediaCombo.labelOf(value))
            currentIndex: Math.max(0, mediaCombo.values.indexOf(mediaCombo.selected))
            enabled: mediaCombo.entry.availability === App.SettingsSearchEntry.Available
            opacity: !enabled ? 0.5 : 1
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            onActivated: index => mediaCombo.picked(mediaCombo.field, mediaCombo.values[index])
        }
        SettingsSearchReason {
            entry: mediaCombo.entry
        }
        SettingsSearchAnchor {
            session: root.searchSession
            entry: mediaCombo.entry
            targetItem: mediaCombo
            viewport: root.searchViewport
            focusItem: mediaBox
        }
        onPicked: (field, value) => root.valuePicked(field, value)
    }
}
