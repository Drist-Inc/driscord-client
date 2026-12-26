pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import driscord
import driscord as App

DiscordPopup {
    id: root
    required property App.Soundboard soundboard
    readonly property var filteredSounds: (root.soundboard?.sounds ?? []).filter(sound => sound.name.toLocaleLowerCase().includes(search.text.toLocaleLowerCase()))
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(440, parent ? parent.width - Theme.space16 : 440)
    height: Math.min(520, parent ? parent.height - Theme.space16 : 520)
    padding: Theme.space16
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onAboutToShow: { search.clear(); root.soundboard?.refresh(); }

    contentItem: ColumnLayout {
        spacing: Theme.space12
        GridLayout {
            id: soundboardHeader
            readonly property bool narrowHeader: root.width < Theme.dp(360)
            columns: narrowHeader ? 1 : 2
            columnSpacing: Theme.space8
            rowSpacing: Theme.space8
            Layout.fillWidth: true

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space8
                Text {
                    text: qsTr("Soundboard")
                    color: Theme.textStrong
                    font { pixelSize: Theme.fontTitle; weight: Font.DemiBold }
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
                IconButton {
                    visible: soundboardHeader.narrowHeader
                    icon.source: "qrc:/icons/x.svg"
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Close")
                    Accessible.name: ToolTip.text
                    onClicked: root.close()
                }
            }
            RowLayout {
                Layout.alignment: soundboardHeader.narrowHeader ? Qt.AlignLeft : Qt.AlignRight
                spacing: Theme.space8
                DiscordButton {
                    objectName: "soundboardRefreshButton"
                    text: qsTr("Refresh")
                    compact: true
                    variant: "neutral"
                    enabled: !(root.soundboard?.busy ?? true)
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Refresh sounds")
                    Accessible.name: ToolTip.text
                    onClicked: root.soundboard?.refresh()
                }
                IconButton {
                    visible: !soundboardHeader.narrowHeader
                    icon.source: "qrc:/icons/x.svg"
                    ToolTip.visible: hovered; ToolTip.text: qsTr("Close")
                    Accessible.name: ToolTip.text
                    onClicked: root.close()
                }
            }
        }
        DiscordTextField {
            id: search
            objectName: "soundboardSearch"
            Layout.fillWidth: true
            placeholderText: qsTr("Search sounds")
            Accessible.name: placeholderText
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: DiscordScrollBar {}
            GridLayout {
                width: parent.width
                columns: 3
                columnSpacing: Theme.space8
                rowSpacing: Theme.space8
                Repeater {
                    model: root.filteredSounds
                    delegate: Rectangle {
                        id: tile
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: Theme.touchTarget * 2 + Theme.space8
                        radius: Theme.radiusControl
                        color: Theme.bgSecondary
                        ColumnLayout {
                            anchors { fill: parent; margins: Theme.space4 }
                            spacing: 0
                            DiscordButton {
                                id: playButton
                                objectName: "soundboardPlay_" + tile.modelData.id
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                variant: "neutral"
                                enabled: root.soundboard?.canPlay ?? false
                                Accessible.name: qsTr("Play %1 for the channel").arg(tile.modelData.name)
                                onClicked: root.soundboard?.play(tile.modelData.id)
                                contentItem: ColumnLayout {
                                    spacing: Theme.space4
                                    IconBox {
                                        source: "qrc:/icons/volume.svg"
                                        color: Theme.textNormal
                                        size: 20
                                        Layout.alignment: Qt.AlignHCenter
                                    }
                                    Text {
                                        text: tile.modelData.name
                                        textFormat: Text.PlainText
                                        color: Theme.textNormal
                                        font.pixelSize: Theme.fontBody
                                        horizontalAlignment: Text.AlignHCenter
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                }
                                background: Rectangle {
                                    radius: Theme.radiusControl
                                    color: playButton.down ? Theme.brandActive : playButton.hovered ? Theme.bgHover : Theme.bgSecondary
                                    border.width: playButton.visualFocus ? 2 : 0
                                    border.color: Theme.focusRing
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 0
                                IconButton {
                                    objectName: "soundboardPreview_" + tile.modelData.id
                                    Layout.fillWidth: true
                                    implicitHeight: Theme.controlHeightCompact
                                    icon.source: "qrc:/icons/headphones.svg"
                                    Accessible.name: qsTr("Preview %1 only for me").arg(tile.modelData.name)
                                    ToolTip.visible: hovered; ToolTip.text: qsTr("Preview only for me")
                                    onClicked: root.soundboard?.preview(tile.modelData.id)
                                }
                                IconButton {
                                    objectName: "soundboardDelete_" + tile.modelData.id
                                    visible: root.soundboard?.canManage ?? false
                                    enabled: !(root.soundboard?.busy ?? true)
                                    implicitHeight: Theme.controlHeightCompact
                                    icon.source: "qrc:/icons/x.svg"
                                    iconColor: Theme.danger
                                    Accessible.name: qsTr("Delete %1").arg(tile.modelData.name)
                                    ToolTip.visible: hovered; ToolTip.text: qsTr("Delete sound")
                                    onClicked: {
                                        deleteDialog.soundId = tile.modelData.id;
                                        deleteDialog.open();
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                width: parent.width - Theme.space16
                visible: root.filteredSounds.length === 0
                text: root.soundboard?.busy ? qsTr("Loading sounds…")
                    : (root.soundboard?.sounds.length ?? 0) > 0 ? qsTr("No matching sounds.")
                    : qsTr("No sounds yet. Add a short audio clip to get started.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
            }
        }
        Text {
            visible: (root.soundboard?.error.length ?? 0) > 0
            text: root.soundboard?.error ?? ""
            textFormat: Text.PlainText
            color: Theme.danger
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Divider { Layout.fillWidth: true }
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: qsTr("Volume")
                font.pixelSize: Theme.fontBody
                color: Theme.textMuted
            }
            DiscordSlider {
                objectName: "soundboardVolume"
                from: 0; to: 1; stepSize: 0.01
                value: root.soundboard?.volume ?? 1
                Layout.fillWidth: true
                Accessible.name: qsTr("Soundboard volume")
                onMoved: if (root.soundboard) root.soundboard.volume = value
            }
            Text {
                textFormat: Text.PlainText
                text: Math.round((root.soundboard?.volume ?? 1) * 100) + "%"
                font.pixelSize: Theme.fontBody
                color: Theme.textNormal
                Layout.preferredWidth: Theme.space32 + Theme.space8
                horizontalAlignment: Text.AlignRight
            }
        }
        Flow {
            Layout.fillWidth: true
            Layout.preferredHeight: childrenRect.height
            spacing: Theme.space8
            DiscordButton {
                objectName: "soundboardAddButton"
                text: root.soundboard?.busy ? qsTr("Working…") : qsTr("Add sound")
                visible: !Platform.isMobile && (root.soundboard?.canManage ?? false)
                enabled: !(root.soundboard?.busy ?? true) && (root.soundboard?.sounds.length ?? 0) < 32
                compact: true
                onClicked: { uploadName.clear(); uploadDialog.file = ""; uploadDialog.open(); }
            }
            DiscordButton {
                text: qsTr("Stop playback")
                variant: "neutral"
                compact: true
                onClicked: root.soundboard?.stop()
            }
        }
    }

    DiscordDialog {
        id: deleteDialog
        objectName: "soundboardDeleteDialog"
        property int soundId: 0
        title: qsTr("Delete sound?")
        preferredWidth: 360
        acceptText: qsTr("Delete")
        acceptVariant: "danger"
        rejectText: qsTr("Cancel")
        onAccepted: root.soundboard?.remove(soundId)
        contentItem: Text {
            text: qsTr("This sound will be removed from the server soundboard.")
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
        }
    }

    DiscordDialog {
        id: uploadDialog
        objectName: "soundboardUploadDialog"
        property url file: ""
        title: qsTr("Add sound")
        preferredWidth: 400
        acceptText: Platform.isWeb ? qsTr("Choose audio file") : qsTr("Upload")
        rejectText: qsTr("Cancel")
        acceptEnabled: uploadName.text.trim().length > 0 && (Platform.isWeb || file.toString().length > 0)
        onAccepted: {
            if (Platform.isWeb)
                root.soundboard?.uploadFromBrowser(uploadName.text);
            else
                root.soundboard?.upload(file, uploadName.text);
        }
        contentItem: ColumnLayout {
            spacing: Theme.space12
            Text {
                text: qsTr("Audio up to 20 seconds, 10 MiB. Shared with this server.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            DiscordTextField {
                id: uploadName
                objectName: "soundboardUploadName"
                placeholderText: qsTr("Sound name")
                Accessible.name: placeholderText
                maximumLength: 32
                Layout.fillWidth: true
            }
            DiscordButton {
                visible: !Platform.isWeb
                text: qsTr("Choose audio file")
                variant: "neutral"
                Layout.fillWidth: true
                onClicked: audioFile.open()
            }
            Text {
                visible: !Platform.isWeb
                text: uploadDialog.file.toString().split("/").pop()
                textFormat: Text.PlainText
                color: Theme.textNormal
                font.pixelSize: Theme.fontBody
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }
        }
    }
    FileDialog {
        id: audioFile
        title: qsTr("Choose audio file")
        nameFilters: [qsTr("Audio files (*.mp3 *.wav *.ogg *.flac *.m4a *.aac)"), qsTr("All files (*)")]
        onAccepted: uploadDialog.file = selectedFile
    }
}
