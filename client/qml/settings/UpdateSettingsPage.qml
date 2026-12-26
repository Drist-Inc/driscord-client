pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import driscord
import driscord as App

SettingsPage {
    id: root

    required property UpdateSettingsSearchDefinition searchDefinition
    required property SettingsSearchSession searchSession

    required property App.UpdateManager updateManager
    required property App.LogExporter logExporter

    property alias selectedReleaseKey: updatesPanel.selectedReleaseKey

    title: qsTr("Advanced")

    Component.onDestruction: root.logExporter?.discard()
    onVisibleChanged: {
        // A native document picker can hide its owning Qt popup.
        // Its accepted/rejected handlers still own the prepared archive.
        if (!visible && !saveLogsDialog.visible)
            root.logExporter?.discard();
    }

    FileDialog {
        id: saveLogsDialog
        objectName: "saveLogsDialog"
        title: qsTr("Save client logs")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("ZIP archives (*.zip)")]
        defaultSuffix: "zip"
        onAccepted: root.logExporter.save(selectedFile)
        onRejected: root.logExporter.discard()
    }

    Connections {
        target: root.logExporter
        function onSent() {
            problemDescription.clear();
        }
        function onArchiveReady() {
            if (!root.visible) {
                root.logExporter.discard();
                return;
            }
            if (Platform.isWeb) {
                root.logExporter.save(root.logExporter.suggestedFile);
                return;
            }
            saveLogsDialog.selectedFile = root.logExporter.suggestedFile;
            saveLogsDialog.open();
        }
    }

    property PlainToolTip activeTip
    Shortcut {
        sequences: [StandardKey.Cancel]
        enabled: root.activeTip?.visible ?? false
        onActivated: root.activeTip.close()
    }

    component TelemetryInfo: IconButton {
        id: info

        iconColor: hovered || visualFocus ? Theme.textStrong : Theme.textMuted
        focusPolicy: Qt.StrongFocus
        hoverEnabled: true
        onHoveredChanged: tip.visible = hovered || visualFocus
        onVisualFocusChanged: tip.visible = hovered || visualFocus
        onVisibleChanged: if (!visible) tip.close()
        onClicked: tip.open()
        Keys.onReturnPressed: tip.open()
        Keys.onEnterPressed: tip.open()

        contentItem: Item {
            Rectangle {
                anchors.centerIn: parent
                width: info.iconSize
                height: width
                radius: width / 2
                color: "transparent"
                border.color: info.iconColor
                Text {
                    anchors.centerIn: parent
                    text: "i"
                    font.pixelSize: Theme.fontCaption
                    font.bold: true
                    color: info.iconColor
                }
            }
        }

        PlainToolTip {
            id: tip
            objectName: info.objectName + "Tip"
            text: info.Accessible.description
            font.pixelSize: Theme.fontBody
            margins: Theme.space8
            padding: Theme.space12
            x: (info.width - width) / 2
            width: Overlay.overlay ? Math.min(Theme.dp(360), Overlay.overlay.width - 2 * margins) : Theme.dp(360)
            closePolicy: Popup.CloseOnPressOutsideParent | Popup.CloseOnEscape
            onAboutToShow: {
                if (root.activeTip !== tip) {
                    root.activeTip?.close();
                    root.activeTip = tip;
                }
            }
        }
    }

    ColumnLayout {
        id: logsCardGroup
        Layout.fillWidth: true
        spacing: reasonlogs.visible ? Theme.space8 : 0
        SettingsCard {
            id: logsCard
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.logs
                targetItem: logsCardGroup
                viewport: root.contentItem
            }
            spacing: Theme.space12

            SettingRow {
                visible: root.logExporter?.telemetryAvailable ?? false
                title: qsTr("Send API diagnostics")
                hint: qsTr("Request timings and errors for this account. Stored for up to 90 days.")
                RowLayout {
                    spacing: Theme.space8
                    TelemetryInfo {
                        objectName: "telemetryInfo"
                        Accessible.name: qsTr("What API data is collected?")
                        Accessible.description: qsTr("Operation name, request time and duration, number of attempts, response code and error type. We also send the platform, client version and random session and request IDs. No passwords or message content.")
                    }
                    DiscordSwitch {
                        objectName: "telemetryEnabledSwitch"
                        checked: root.logExporter?.telemetryEnabled ?? false
                        Accessible.name: qsTr("Send API diagnostics")
                        onToggled: root.logExporter.telemetryEnabled = checked
                    }
                }
            }

            SettingRow {
                visible: root.logExporter?.telemetryAvailable ?? false
                title: qsTr("Send media diagnostics")
                hint: qsTr("Audio and video quality for this account. Stored for up to 90 days.")
                RowLayout {
                    spacing: Theme.space8
                    TelemetryInfo {
                        objectName: "mediaTelemetryInfo"
                        Accessible.name: qsTr("What media data is collected?")
                        Accessible.description: qsTr("Call and stream events, latency, packet loss, bitrate, codec, resolution and frame rate. We also send the platform, client version, session ID and stream IDs. No audio, video or screen recordings.")
                    }
                    DiscordSwitch {
                        objectName: "mediaTelemetryEnabledSwitch"
                        checked: root.logExporter?.mediaTelemetryEnabled ?? false
                        Accessible.name: qsTr("Send media diagnostics")
                        onToggled: root.logExporter.mediaTelemetryEnabled = checked
                    }
                }
            }

            Text {
                textFormat: Text.PlainText
                text: root.entryTitle(root.searchDefinition.logs)
                color: Theme.textStrong
                font {
                    pixelSize: Theme.fontMd
                    bold: true
                }
            }

            Text {
                textFormat: Text.PlainText
                text: root.entryHint(root.searchDefinition.logs)
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            GridLayout {
                columns: root.mobile && width < Theme.dp(300) ? 1 : 2
                Layout.fillWidth: true
                Text {
                    text: qsTr("Problem description")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: root.mobile
                    color: Theme.textNormal
                    font {
                        pixelSize: Theme.fontBody
                        weight: Font.DemiBold
                    }
                }
                Text {
                    text: qsTr("optional")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: root.mobile ? Theme.dp(96) : 96
                color: Theme.bgTertiary
                radius: Theme.radiusControl
                border.color: problemDescription.activeFocus ? Theme.focusRing : Theme.popupBorder

                Flickable {
                    objectName: "logProblemScroll"
                    anchors.fill: parent
                    anchors.margins: Theme.space8
                    contentWidth: width
                    contentHeight: problemDescription.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: DiscordScrollBar {
                        policy: ScrollBar.AlwaysOff
                    }

                    TextArea.flickable: TextArea {
                        id: problemDescription
                        objectName: "logProblemDescription"
                        padding: Theme.space4
                        enabled: root.searchDefinition.logs.availability === App.SettingsSearchEntry.Available
                        placeholderText: qsTr("Describe the problem: what happened and how to reproduce it…")
                        placeholderTextColor: Theme.textFaint
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        Accessible.name: qsTr("Problem description (optional)")
                        Accessible.description: root.logExporter.failed ? root.logExporter.statusText : ""
                        background: null
                    }
                }
            }

            Text {
                text: qsTr("The log archive and description will be sent to admin in direct messages.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            Text {
                objectName: "logExportStatus"
                text: root.logExporter.statusText
                textFormat: Text.PlainText
                color: root.logExporter.failed ? Theme.dangerText : Theme.textMuted
                font.pixelSize: Theme.fontBody
                visible: text.length > 0
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            Flow {
                Layout.fillWidth: true
                Layout.preferredHeight: childrenRect.height
                layoutDirection: Qt.RightToLeft
                spacing: Theme.space8
                DiscordButton {
                    objectName: "sendLogsButton"
                    text: qsTr("Send to admin")
                    variant: "primary"
                    enabled: root.searchDefinition.logs.availability === App.SettingsSearchEntry.Available
                    onClicked: root.logExporter.sendToAdmin(problemDescription.text)
                }
                DiscordButton {
                    objectName: "exportLogsButton"
                    text: qsTr("Export logs…")
                    variant: "neutral"
                    enabled: root.searchDefinition.logs.availability === App.SettingsSearchEntry.Available
                    onClicked: root.logExporter.prepare()
                }
            }
        }
        SettingsSearchReason {
            id: reasonlogs
            entry: root.searchDefinition.logs
        }
    }

    SettingsCard {
        visible: !Platform.isWeb
        UpdatePanel {
            id: updatesPanel
            updateManager: root.updateManager
            statusObjectName: "searchReason-" + root.searchDefinition.updates.key

            property SettingsSearchAnchor channelSearchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.channel
                targetItem: updatesPanel.trackPicker
                viewport: root.contentItem
                focusItem: updatesPanel.trackPicker
            }
            property SettingsSearchAnchor versionSearchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.version
                targetItem: updatesPanel.versionGroup
                viewport: root.contentItem
                focusItem: updatesPanel.versionPicker
            }
            property SettingsSearchAnchor updateSearchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.updates
                targetItem: updatesPanel.versionGroup
                viewport: root.contentItem
                focusItem: updatesPanel.actionButton.enabled ? updatesPanel.actionButton : updatesPanel.versionPicker
            }
        }
    }
}
