pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Media media
    required property App.Activities activities
    property App.Soundboard soundboard: null

    objectName: "voiceStatusBanner"

    required property App.Call call
    readonly property bool isReconnecting: root.call.state === App.Call.Reconnecting
    readonly property bool isConnecting: root.call.state === App.Call.Connecting || isReconnecting
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property color statusColor: isConnecting ? Theme.yellow : Theme.green
    readonly property int screenFpsLimit: Platform.isWeb ? root.media.sharingMaxFps : 0
    readonly property bool voiceStatsVisible: (voiceStatsLoader.item as VoiceStatsPopup)?.visible ?? false
    readonly property bool soundboardVisible: (soundboardPopupLoader.item as SoundboardPopup)?.visible ?? false

    signal leaveRequested
    signal cameraRequested
    signal shareRequested
    signal activityRequested
    signal channelRequested

    implicitHeight: Theme.headerHeight * (root.media.sharing ? 2 : 1)
        + (root.media.sharing ? 1 : 0)
        + (root.call.connected ? Theme.controlHeightCompact + Theme.space8 + Theme.space4 : 0)
    color: Theme.bgFloating
    radius: Theme.cornerRadius(Theme.radiusSurface)
    clip: true

    component BannerButton: DiscordButton {
        id: bannerButton
        property string iconSource: ""
        property bool active: false
        variant: active ? "primary" : "neutral"
        compact: true
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Accessible.name: text
        ToolTip.visible: hovered
        contentItem: Item {
            implicitWidth: 18
            implicitHeight: 18
            IconBox {
                anchors.centerIn: parent
                source: bannerButton.iconSource
                color: bannerButton.enabled ? bannerButton.textColor : Theme.textFaint
                size: 18
            }
        }
    }

    ColumnLayout {
        id: content
        spacing: 0
        anchors { fill: parent; leftMargin: Theme.space8; rightMargin: Theme.space8 }

        RowLayout {
            objectName: "streamRow"
            visible: root.media.sharing
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.headerHeight

            IconButton {
                objectName: "streamSettingsButton"
                id: streamSettingsButton
                Layout.preferredWidth: Theme.controlHeightCompact; Layout.preferredHeight: Theme.controlHeightCompact
                focusPolicy: Qt.TabFocus
                icon.source: "qrc:/icons/monitor.svg"
                iconColor: Theme.textOnAccent
                restColor: Theme.green
                hoverColor: Theme.green
                ToolTip.visible: hovered || visualFocus
                ToolTip.text: qsTr("Stream settings")
                Accessible.name: ToolTip.text
                onClicked: root.shareRequested()

                background: Rectangle {
                    radius: Theme.radiusControl
                    color: streamSettingsButton.down || streamSettingsButton.hovered
                        ? Theme.green : streamSettingsButton.restColor
                    border.width: streamSettingsButton.visualFocus ? 2 : 0
                    border.color: Theme.focusRing
                }
            }

            ColumnLayout {
                spacing: 0
                Layout.fillWidth: true
                Text {
                    objectName: "streamSource"
                    text: root.media.sharingSource.length > 0 ? root.media.sharingSource : qsTr("Screen")
                    textFormat: Text.PlainText
                    color: Theme.textNormal
                    elide: Text.ElideRight; Layout.fillWidth: true
                    font { pixelSize: Theme.fontBody; bold: true }
                }
                Text {
                    objectName: "streamStatus"
                    textFormat: Text.PlainText
                    text: {
                        if (root.media.sharingPaused)
                            return qsTr("Paused")
                        return root.screenFpsLimit > 0 ? qsTr("Live - up to %1 FPS").arg(root.screenFpsLimit)
                                                       : qsTr("Streaming")
                    }
                    color: root.screenFpsLimit > 0 && !root.media.sharingPaused ? Theme.yellow : Theme.textMuted
                    font.pixelSize: Theme.fontSm
                    elide: Text.ElideRight; Layout.fillWidth: true
                }
            }

            IconButton {
                objectName: "stopStreamButton"
                icon.source: "qrc:/icons/monitor-off.svg"
                iconColor: Theme.red
                ToolTip.visible: hovered; ToolTip.text: qsTr("Stop streaming")
                Accessible.name: qsTr("Stop streaming")
                onClicked: root.media.stopSharing()
            }
        }

        Divider {
            objectName: "streamStatusDivider"
            visible: root.media.sharing
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space8
            Layout.rightMargin: Theme.space8
        }

        RowLayout {
            id: statusRow
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.headerHeight

            Rectangle {
                id: signalIcon
                color: Theme.classicChrome && !Theme.classicHalfLife ? Theme.classicCrtBg
                    : (signalMouse.containsMouse || root.voiceStatsVisible) && root.call.connected ? Theme.bgHover : "transparent"
                radius: Theme.cornerRadius(Theme.radiusControl)
                Layout.preferredWidth: Theme.controlHeightCompact; Layout.preferredHeight: Theme.controlHeightCompact
                ToolTip.visible: signalMouse.containsMouse && root.call.connected && !root.voiceStatsVisible
                ToolTip.text: qsTr("Voice connection details")
                Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }

                ClassicBevel {
                    anchors.fill: parent
                    visible: Theme.classicChrome && !Theme.classicHalfLife
                    raised: false
                    singleLine: true
                }

                ClassicLed {
                    anchors.centerIn: parent
                    visible: Theme.classicChrome && !Theme.classicHalfLife && !root.isConnecting
                    lit: root.call.connected
                    size: 10
                    onColor: Theme.classicLedOn
                }

                BusyIndicator {
                    anchors.centerIn: parent
                    width: 18; height: 18
                    visible: root.isConnecting
                    running: visible && root.windowVisible
                    palette.dark: Theme.classicChrome ? Theme.classicLedWarn : root.statusColor
                }
                IconBox {
                    anchors.centerIn: parent
                    source: "qrc:/icons/signal.svg"
                    color: root.statusColor
                    size: 18
                    visible: !root.isConnecting && (!Theme.classicChrome || Theme.classicHalfLife)
                }
                MouseArea {
                    id: signalMouse
                    objectName: "voiceStatsButton"
                    anchors.fill: parent
                    cursorShape: root.call.connected ? Qt.PointingHandCursor : Qt.ArrowCursor
                    hoverEnabled: true
                    onClicked: {
                        if (root.voiceStatsVisible) {
                            (voiceStatsLoader.item as VoiceStatsPopup).close();
                        } else if (root.call.connected) {
                            voiceStatsLoader.active = true;
                            (voiceStatsLoader.item as VoiceStatsPopup).open();
                        }
                    }
                }
            }

            ColumnLayout {
                spacing: 0
                Layout.fillWidth: true
                Text {
                    text: root.call.ringing ? qsTr("Calling…") : root.isReconnecting ? qsTr("Reconnecting…")
                        : root.isConnecting ? qsTr("Connecting…") : qsTr("Voice connected")
                    color: root.statusColor
                    elide: Text.ElideRight; Layout.fillWidth: true
                    font { pixelSize: Theme.fontBody; bold: true }
                }
                Text {
                    objectName: "voiceLocation"
                    text: [root.call.serverName, root.call.channelName]
                        .filter(name => name.length > 0).join(" / ")
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSm
                    elide: Text.ElideRight; Layout.fillWidth: true

                    HoverHandler {
                        id: locationHover
                        cursorShape: Qt.PointingHandCursor
                    }
                    TapHandler {
                        onTapped: root.channelRequested()
                    }
                    font.underline: locationHover.hovered
                }
            }

            IconButton {
                objectName: "leaveCallButton"
                icon.source: "qrc:/icons/phone-off.svg"
                ToolTip.visible: hovered; ToolTip.text: qsTr("Disconnect")
                Accessible.name: qsTr("Disconnect")
                onClicked: root.leaveRequested()
            }
        }

        RowLayout {
            id: controlsRow
            visible: root.call.connected
            spacing: Theme.space8
            Layout.fillWidth: true
            Layout.topMargin: Theme.space4
            Layout.bottomMargin: Theme.space8

            BannerButton {
                objectName: "cameraButton"
                text: qsTr("Camera")
                iconSource: root.media.cameraOn ? "qrc:/icons/video-off.svg" : "qrc:/icons/video.svg"
                active: root.media.cameraOn
                enabled: root.call.canVideo || root.media.cameraOn
                ToolTip.text: root.media.cameraOn ? qsTr("Turn off camera")
                    : !root.call.canVideo ? qsTr("Video is not allowed in this channel") : qsTr("Turn on camera")
                onClicked: root.media.cameraOn ? root.media.stopCamera() : root.cameraRequested()
            }
            BannerButton {
                objectName: "shareButton"
                visible: root.media.screenSharingSupported
                text: qsTr("Screen")
                iconSource: "qrc:/icons/monitor.svg"
                active: root.media.sharing
                enabled: root.call.canStream || root.media.sharing
                ToolTip.text: root.media.sharing ? qsTr("Stop sharing")
                    : !root.call.canStream ? qsTr("Streaming is not allowed in this channel") : qsTr("Share screen")
                onClicked: root.media.sharing ? root.media.stopSharing() : root.shareRequested()
            }
            BannerButton {
                objectName: "activityButton"
                visible: root.activities.supported && !root.call.privateCall
                text: root.activities.joined ? qsTr("Return to activity") : qsTr("Activities")
                ToolTip.text: root.activities.joined ? qsTr("Return to activity") : qsTr("Activities")
                iconSource: "qrc:/icons/server-tag-rocket.svg"
                active: root.activities.joined
                enabled: root.activities.available || root.activities.joined
                onClicked: {
                    root.activities.open();
                    root.activityRequested();
                }
            }
            BannerButton {
                objectName: "soundboardButton"
                visible: root.soundboard !== null && !root.call.privateCall
                text: qsTr("Soundboard")
                ToolTip.text: qsTr("Soundboard")
                iconSource: "qrc:/icons/volume.svg"
                active: root.soundboardVisible
                onClicked: {
                    if (root.soundboardVisible) {
                        (soundboardPopupLoader.item as SoundboardPopup).close();
                    } else {
                        soundboardPopupLoader.active = true;
                        (soundboardPopupLoader.item as SoundboardPopup).open();
                    }
                }
            }
        }
    }

    // Parented to the signal button, so pressing it toggles the popup instead
    // of closing it as an outside press; placed over the whole panel.
    Loader {
        id: voiceStatsLoader
        active: false
        sourceComponent: VoiceStatsPopup {
            objectName: "voiceStatsPopup"
            parent: signalIcon
            call: root.call
            x: Theme.space8 - (content.x + statusRow.x + signalIcon.x)
            y: -(content.y + statusRow.y + signalIcon.y) - height - Theme.space8
            width: root.width - Theme.space16
        }
    }
    Loader {
        id: soundboardPopupLoader
        active: false
        sourceComponent: SoundboardPopup {
            objectName: "soundboardPopup"
            soundboard: root.soundboard
        }
    }
}
